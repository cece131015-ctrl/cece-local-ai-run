// motor_cece.hpp - el motor propio (nucleo/) con la misma forma que Motor (llama.cpp), para que el chat y el banco
// de pruebas funcionen igual con los dos:  --motor cece  |  --motor llama  |  (auto: el propio si sabe ese modelo).
#pragma once

#include "motor.hpp"

#include "../nucleo/src/charla/charla.hpp"
#include "hardware.hpp"
#include "lector_ik.hpp"
#include "lector_llama.hpp"

#include <nlohmann/json.hpp>

#include <memory>

namespace cece {

// ¿Sabe el motor propio ejecutar este modelo?
inline bool motor_cece_sabe(const InfoModelo & m) {
    return nucleo::arq_soportada(m.arch);
}

struct OpcionesCece {
    double ram_expertos_gb = 0;  // 0 = la mitad de la RAM libre
    bool adivino = true;
    int adivino_extra = 0;  // fijos de más; los dudosos ya los añade el adivino solo
    int gpu = -1;                // -1 automático (todas las dedicadas), -2 ninguna, -3 todas
    std::vector<int> gpus;       // una lista concreta (--gpu 0,1)
    double vram_gb = 0;          // 0 = automático
    bool perfil = true;          // recordar los expertos más usados de cada modelo
    int lote = 0;                // tokens por trozo al leer el prompt (0 = plan automático)
    bool especulativa = true;    // comprobar de golpe lo que ya se escribió antes (n-gramas)
    bool borrador_propio = true; // ⚡ y, si eso no da pistas, lo que propone el propio modelo con menos expertos
    int borrador = 6;
    std::string leer = "auto";   // 🔀 quién lee el prompt: ik (ik_llama.cpp) | llama (llama.cpp) | cece (el propio) | auto (el más rápido)
    bool leer_pedido = false;    // lo pidió el usuario (--leer o config), no es el valor por defecto
};

class MotorCece {
  public:
    bool ve_imagenes() const { return false; }  // 🖼 (el motor propio aún no tiene visión)
    Muestreo muestreo;

    uint32_t contexto() const { return ch_ ? (uint32_t) ch_->contexto() : 0; }
    int tokens_de(const std::string & t) const { return ch_ ? (int) ch_->tokenizador().tokenizar(t, false, false).size() : (int) t.size() / 4; }
    bool especulativa() const { return espec_; }
    const std::string & aviso_especulativa() const { return aviso_; }
    std::string descripcion() const { return ch_ ? ch_->descripcion() : ""; }
    std::string aviso_contexto() const { return ch_ ? ch_->aviso_contexto() : ""; }
    std::string aviso_memoria() const { return ch_ ? ch_->aviso_memoria() : ""; }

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
            o.borrador_propio = oc.borrador_propio;
            o.borrador = oc.borrador;
            {   // la caché K/V (en float) como mucho en el 40 % de la RAM libre, como con llama.cpp
                uint64_t total = 0, libre = 0;
                leer_ram(total, libre);
                o.ram_kv_max = (uint64_t) ((double) libre * 0.4);
            }
            espec_ = oc.especulativa;
            // Perfil de expertos de este modelo (#477): qué expertos usa más, para tenerlos listos la próxima vez.
            if (oc.perfil) o.perfil = carpeta_datos() / "perfiles" / ruta(ruta_txt(m.archivos.at(0).stem()) + ".perfil");
            ch_ = std::make_unique<nucleo::Charla>(m.archivos.at(0), o);
            if (!ch_->aviso_gpu().empty()) aviso_ = "gráfica: " + ch_->aviso_gpu() + " (sigo en la CPU)";
            preparar_lector(m, p, oc);
            rehacer_muestreo();
            // 📖 El diccionario Engram (lo tuyo: chats, código, documentos) también propone borradores al motor propio.
            if (oc.especulativa && Engram::global().activo()) {
                Engram::global().precargar();
                nucleo::Charla * ch = ch_.get();
                ch_->usar_proponedor([ch](const std::vector<int32_t> & mem, int32_t t, int max) {
                    return engram_borrador(mem, t, max, [ch](int32_t x) { return ch->tokenizador().pieza(x, false); },
                                           [ch](const std::string & x) { return ch->tokenizador().tokenizar(x, false, false); });
                });
            }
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

    // 🚦 Lote continuo: varias peticiones a la vez (servir --paralelo N).  Cada conversación con su memoria K/V de
    // `contexto()` tokens, o menos si no caben todas en un tercio de la RAM libre.
    bool activar_lote(int huecos, std::string & aviso) {
        if (!ch_ || huecos < 2) return false;
        uint64_t total = 0, libre = 0;
        leer_ram(total, libre);
        const uint64_t por_token = std::max<uint64_t>(1, ch_->modelo().bytes_kv_por_token());
        int ctx = ch_->contexto();
        const uint64_t cabe = libre / 3 / por_token / (uint64_t) huecos;
        if ((uint64_t) ctx > cabe) {
            ctx = (int) std::max<uint64_t>(1024, cabe / 256 * 256);
            aviso = fmt("con %d conversaciones a la vez, cada una tiene %d tokens de contexto (no caben más en la RAM)", huecos, ctx);
        }
        lote_ = std::make_unique<nucleo::LoteCharla>(*ch_, huecos, ctx);
        return true;
    }
    bool en_lote() const { return lote_ != nullptr; }
    nucleo::EstadisticasLote estadisticas_lote() const { return lote_ ? lote_->estadisticas() : nucleo::EstadisticasLote{}; }

    Respuesta responder(const std::vector<Mensaje> & mensajes, const std::string & sistema, const NivelPensar & nivel,
                        int max_tokens, int & olvidados) {
        if (lote_) return responder_lote(mensajes, sistema, nivel, max_tokens, olvidados);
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
        GuardaVigia vigia;
        const nucleo::ResultadoCharla x = ch_->responder(h, sistema, pz, max_tokens, olvidados, [&](const std::string & s, bool razon) {
            vigiar(s, razon);
            if (g_callado) return !hay_que_parar();
            if (al_destino(s, razon)) return !hay_que_parar();
            if (razon) {
                if (!en_razon) { std::printf("%s💭 ", TENUE); en_razon = true; }
                std::printf("%s%s", TENUE, s.c_str());
            } else {
                if (en_razon) { std::printf("%s\n\n", RESET); en_razon = false; }
                std::printf("%s", s.c_str());
            }
            std::fflush(stdout);
            return !hay_que_parar();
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
        r.razon_sin_sitio = x.razon_sin_sitio;
        r.tokens_razon = x.tokens_razon;
        r.repasos = x.repasos;
        r.propuestos = x.propuestos;
        r.aceptados = x.aceptados;
        apuntar_lectura(x);
        r.lector = x.lector_externo && lector_ ? lector_->nombre() : "cece";
        tras_vigia(vigia.v, r);
        return r;
    }

    Respuesta responder_lote(const std::vector<Mensaje> & mensajes, const std::string & sistema, const NivelPensar & nivel,
                             int max_tokens, int & olvidados) {
        nucleo::TrabajoLote t;
        for (const auto & m : mensajes) t.historial.push_back({m.rol, m.texto, m.razonamiento});
        t.sistema = sistema;
        t.pensar.activo = nivel.activo();
        t.pensar.presupuesto = nivel.presupuesto();
        if (const char * e = nivel.esfuerzo()) t.pensar.esfuerzo = e;
        if (nivel.xmax()) t.pensar.instruccion = NivelPensar::kInstruccionXmax;
        t.max_tokens = max_tokens;
        t.muestreo = ch_->muestreo;
        if (g_temp_hilo >= 0) t.muestreo.temp = (float) g_temp_hilo;
        if (g_top_p_hilo >= 0) t.muestreo.top_p = (float) g_top_p_hilo;
        t.conversacion = g_conversacion;
        DestinoTrozo * d = g_destino;  // (la salida llega desde el hilo del lote)
        GuardaVigia vigia;
        VigiaBucle * v = &vigia.v;
        t.salida = [d, v](const std::string & s, bool razon) {
            if (v->meter(s, razon)) return false;  // 🔁 repetía lo mismo: se corta
            return !g_parar.load() && (d ? (*d)(s, razon) : true);
        };
        const nucleo::ResultadoCharla x = lote_->atender(t);
        Respuesta r;
        r.texto = recortar(x.texto);
        r.razonamiento = recortar(x.razonamiento);
        r.error = x.error;
        r.tokens = x.tokens;
        r.olvidados = olvidados;
        r.leidos = x.leidos;
        r.reutilizados = x.reutilizados;
        r.tok_s = x.tok_s;
        r.lectura_tok_s = x.lectura_tok_s;
        r.segundos = x.segundos;
        r.parada = x.parada;
        r.razon_recortada = x.razon_recortada;
        r.razon_sin_sitio = x.razon_sin_sitio;
        r.tokens_razon = x.tokens_razon;
        r.huella = x.huella;
        r.lector = "cece";
        tras_vigia(vigia.v, r);
        return r;
    }

    Respuesta medir(int n_prompt, int n_gen, bool) {
        if (lector_) lector_->reiniciar();  // el banco mide la lectura entera cada vez
        const nucleo::ResultadoCharla x = ch_->medir(n_prompt, n_gen);
        apuntar_lectura(x);
        Respuesta r;
        r.lector = x.lector_externo && lector_ ? lector_->nombre() : "cece";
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

    // 📊 Para el panel: la cocina de expertos y el adivino, en números.
    nlohmann::json metricas_json() const {
        nlohmann::json j = nlohmann::json::object();
        if (!ch_) return j;
        if (ch_->cocina()) {
            const auto s = ch_->cocina()->estadisticas();
            j["cocina"] = {{"pedidos", s.pedidos}, {"en_ram_pct", std::round(s.acierto_ram() * 10) / 10}, {"traidos_ssd", s.traidos},
                           {"mb_traidos", std::round(s.bytes_traidos / 1048576.0)}, {"ms_esperando", std::round(s.ms_esperando)},
                           {"adivino_acierta_pct", std::round(s.precision_adivino() * 10) / 10},
                           {"adivino_cubre_pct", std::round(s.cobertura_adivino() * 10) / 10}, {"no_leidos", s.cancelados},
                           {"gpu_pedidos", s.gpu_pedidos}};
        }
        j["adivino"] = ch_->resumen_adivino();
        j["expertos"] = ch_->tiene_expertos();
        nlohmann::json g = nlohmann::json::array();
        for (const auto & c : ch_->cocineros())
            g.push_back({{"nombre", c->gpu().nombre}, {"envios", c->est.envios}, {"ms", std::round(c->est.ms_esperando)},
                         {"mb_subidos", std::round(c->est.bytes_subidos / 1048576.0)}});
        j["graficas"] = g;
        return j;
    }

    // ⚡ El contexto del chat se guarda en disco (K/V y estado recurrente): al continuarlo no se vuelve a leer.
    std::string huella_estado() const { return ch_ ? "cece-" + ch_->huella() : "cece"; }
    bool guardar_estado(const fs::path & f) { return ch_ && ch_->guardar_estado(f); }
    size_t cargar_estado(const fs::path & f) { return ch_ ? ch_->cargar_estado(f) : 0; }
    // 🧠 En la RAM (mismos bytes que el archivo).
    bool guardar_estado_ram(std::vector<uint8_t> & b, size_t max_bytes) { return ch_ && ch_->guardar_estado(b, max_bytes); }
    size_t cargar_estado_ram(const std::vector<uint8_t> & b) { return ch_ ? ch_->cargar_estado(b) : 0; }

    // 🔀 Motor mixto: quién lee el prompt ("ik", "llama", "cece" o "auto") y por qué no se usa el lector si se pidió.
    const std::string & modo_lectura() const { return modo_leer_; }
    const std::string & aviso_lectura() const { return aviso_leer_; }
    double velocidad_lectura_llama() const { return vel_llama_; }
    const std::string & nota_lectura() const { return nota_leer_; }
    const char * nombre_lector() const { return lector_ ? lector_->nombre() : (lector_pedido_.empty() ? "llama.cpp" : lector_pedido_.c_str()); }
    double velocidad_lectura_cece() const { return vel_cece_; }
    // En una línea: quién lee y quién escribe (para el registro de «servir» y la app).
    std::string resumen_lectura() const {
        if (lector_ && (modo_leer_ == "ik" || modo_leer_ == "llama" || modo_leer_ == "auto"))
            return std::string(" · 🔀 lee ") + lector_->nombre() + (modo_leer_ == "auto" ? " (o el propio, el más rápido)" : "") +
                   ", escribe el motor propio";
        return " · lee y escribe el motor propio" + (nota_leer_.empty() ? std::string() : " (" + nota_leer_ + ")");
    }

  private:
    std::unique_ptr<nucleo::Charla> ch_;
    std::unique_ptr<nucleo::LoteCharla> lote_;  // (se destruye antes que ch_)
    std::string aviso_;
    bool espec_ = true;
    std::unique_ptr<Lector> lector_;
    std::string modo_leer_ = "cece", aviso_leer_;
    double vel_llama_ = 0, vel_cece_ = 0;  // tok/s medidos al leer prompts (media móvil): el lector externo y el propio
    std::string lector_pedido_, nota_leer_;
    int lecturas_ = 0, fallos_lector_ = 0;
    int n_llama_ = 0, n_cece_ = 0;  // lecturas medidas (de 64 tokens o más) en esta sesión
    // Lo medido se guarda por modelo (perfiles/<modelo>.lectura): la próxima vez, --leer auto empieza con el más
    // rápido, y si el propio le saca más de un 15 % a llama.cpp ni siquiera se abre llama.cpp (ahorra RAM y carga).
    // Con otra versión del motor o otro equipo (SIMD, hilos) se vuelve a medir.
    fs::path archivo_lectura_;
    std::string firma_lectura_;

    void cargar_velocidades() {
        std::string txt;
        if (archivo_lectura_.empty() || !leer_archivo(archivo_lectura_, txt)) return;
        try {
            const nlohmann::json j = nlohmann::json::parse(txt);
            if (j.value("firma", "") != firma_lectura_) return;
            vel_llama_ = j.value("llama", 0.0);
            vel_cece_ = j.value("cece", 0.0);
            n_llama_ = std::min(2, j.value("n_llama", 0));
            n_cece_ = std::min(2, j.value("n_cece", 0));
        } catch (...) {
        }
    }
    void guardar_velocidades() {
        // Se guardan también cuántas medidas hay: la decisión se toma con dos de cada uno (la primera de cada motor
        // lee con la caché fría), aunque lleguen en sesiones distintas.
        if (archivo_lectura_.empty()) return;
        nlohmann::json j;
        j["firma"] = firma_lectura_;
        j["llama"] = vel_llama_;
        j["cece"] = vel_cece_;
        j["n_llama"] = n_llama_;
        j["n_cece"] = n_cece_;
        std::error_code ec;
        fs::create_directories(archivo_lectura_.parent_path(), ec);
        escribir_archivo(archivo_lectura_, j.dump());
    }

    // 🔀 ik_llama.cpp con este modelo: se prueba una vez (aparte, por si se para) y se comprueba que deja la misma memoria
    // que calcularía el motor propio.  El resultado se guarda en perfiles/<modelo>.ik (se repite si cambia el modelo, la
    // versión de ik_llama.cpp o la del programa).
    fs::path archivo_ik(const InfoModelo & m) const { return carpeta_datos() / "perfiles" / ruta(ruta_txt(m.archivos.at(0).stem()) + ".ik"); }
    std::string firma_ik(const InfoModelo & m) const {
        std::error_code ec;
        const auto t = fs::last_write_time(m.archivos.at(0), ec).time_since_epoch().count();
        return std::string("3.10.1 · ") + BibliotecaIk::una().commit + " · " + std::to_string(m.bytes_total) + " · " + std::to_string((long long) t);
    }
    void apuntar_ik(const InfoModelo & m, bool ok, const std::string & motivo, double dif) {
        nlohmann::ordered_json j;
        j["firma"] = firma_ik(m);
        j["ok"] = ok;
        j["motivo"] = motivo;
        j["diferencia"] = dif;
        std::error_code ec;
        fs::create_directories(archivo_ik(m).parent_path(), ec);
        escribir_archivo(archivo_ik(m), j.dump(2));
    }
    // false si ya se sabe que no vale (o si la prueba aparte falla ahora); `motivo` dice por qué.
    // `reordenar`: se prueba igual que se va a abrir (con la copia reordenada o sin ella).
    bool ik_comprobado(const InfoModelo & m, std::string & motivo, bool reordenar) {
        std::string t;
        if (leer_archivo(archivo_ik(m), t)) {
            try {
                const auto j = nlohmann::ordered_json::parse(t);
                if (j.value("firma", "") == firma_ik(m)) {
                    if (!j.value("ok", false)) { motivo = j.value("motivo", "no vale con este modelo"); return false; }
                    ik_ya_validado_ = true;
                    return true;
                }
            } catch (...) {}
        }
        ik_ya_validado_ = false;
        if (std::getenv("CECE_SIN_PRUEBA_IK")) return true;
        std::printf("   %s🔀 Probando ik_llama.cpp con este modelo (solo la primera vez)…%s\n", TENUE, RESET);
        std::fflush(stdout);
        if (!probar_ik_aparte(m.archivos.at(0), motivo, reordenar)) { apuntar_ik(m, false, motivo, 0); return false; }
        return true;
    }
    bool ik_ya_validado_ = false;
    // Lee un texto corto con los dos y compara la memoria que dejan (K/V y estado recurrente), capa a capa.
    bool validar_ik(LectorIk & l, const InfoModelo & m, std::string & motivo, double & dif) {
        if (ik_ya_validado_) return true;
        auto & mod = ch_->modelo();
        std::vector<int32_t> t = ch_->tokenizador().tokenizar(
            "El motor lee el prompt con ik_llama.cpp y escribe la respuesta con el propio. The quick brown fox jumps over "
            "the lazy dog; 1234 + 5678 = 6912. ¿Qué tal estás hoy? Fine, thanks!", false, true);
        if (t.size() > 64) t.resize(64);
        const int n = (int) t.size();
        if (n < 8) return true;  // (sin texto que comparar)
        nucleo::Estado a = mod.nuevo_estado(n + 8), b = mod.nuevo_estado(n + 8);
        std::vector<float> lg;
        mod.evaluar(a, t.data(), n, lg, false);
        if (!l.leer(t, 0, n, b)) {
            motivo = "no pudo leer (" + l.motivo() + ")";
            apuntar_ik(m, false, motivo, 0);
            return false;
        }
        l.reiniciar();
        // Diferencia relativa (norma 2) de cada parte de cada capa; se queda la peor.
        auto rel = [](const std::vector<float> & x, const std::vector<float> & y, size_t n_) {
            double d = 0, r = 0;
            for (size_t i = 0; i < n_ && i < x.size() && i < y.size(); ++i) {
                d += ((double) x[i] - y[i]) * ((double) x[i] - y[i]);
                r += (double) x[i] * x[i];
            }
            return r > 0 ? std::sqrt(d / r) : std::sqrt(d);
        };
        dif = 0;
        for (size_t il = 0; il < a.k.size(); ++il) {
            const size_t fk = (size_t) a.dk[il], fv = (size_t) a.dv[il];
            dif = std::max(dif, rel(a.k[il], b.k[il], fk * (size_t) n));
            dif = std::max(dif, rel(a.v[il], b.v[il], fv * (size_t) n));
            if (il < a.conv.size() && !a.conv[il].empty()) {
                dif = std::max(dif, rel(a.conv[il], b.conv[il], a.conv[il].size()));
                dif = std::max(dif, rel(a.ssm[il], b.ssm[il], a.ssm[il].size()));
            }
            if (std::getenv("CECE_DEPURAR"))
                std::fprintf(stderr, "[lector] capa %zu: K %.4f V %.4f conv %.4f ssm %.4f\n", il, rel(a.k[il], b.k[il], fk * (size_t) n),
                             rel(a.v[il], b.v[il], fv * (size_t) n), il < a.conv.size() ? rel(a.conv[il], b.conv[il], a.conv[il].size()) : 0.0,
                             il < a.ssm.size() ? rel(a.ssm[il], b.ssm[il], a.ssm[il].size()) : 0.0);
        }
        const bool ok = dif < 0.15;  // (cuantizados: unas centésimas; si algo no casa, del orden de 1)
        if (!ok) motivo = fmt("no deja la misma memoria que el motor propio con este modelo (diferencia %.0f %%)", dif * 100);
        apuntar_ik(m, ok, ok ? "" : motivo, dif);
        if (std::getenv("CECE_DEPURAR")) std::fprintf(stderr, "[lector] ik_llama.cpp frente al propio: diferencia %.4f\n", dif);
        return ok;
    }

    // 🔀 Quién lee el prompt.  Lo normal ("ik"): ik_llama.cpp lee TODOS los tokens del prompt (también los mensajes
    // cortos) y el motor propio escribe todos los de la respuesta.  Si ik_llama.cpp no está o no sabe con este modelo,
    // lee llama.cpp; y si tampoco, el propio (se dice por qué).  "llama": llama.cpp; "cece": el propio; "auto": el que
    // mida más rápido en este equipo.
    void preparar_lector(const InfoModelo & m, const Plan & p, const OpcionesCece & oc) {
        lector_.reset();
        modo_leer_ = "cece";
        aviso_leer_.clear();
        nota_leer_.clear();
        lee_propio_ya_ = false;
        vel_llama_ = vel_cece_ = 0;
        n_llama_ = n_cece_ = 0;
        if (oc.leer == "cece") return;
        const bool forzado = oc.leer != "auto";
        const bool probar_ik = oc.leer != "llama";
        BibliotecaIk & bik = BibliotecaIk::una();
        lector_pedido_ = probar_ik ? "ik_llama.cpp" : "llama.cpp";
        archivo_lectura_ = carpeta_datos() / "perfiles" / ruta(ruta_txt(m.archivos.at(0).stem()) + ".lectura");
        firma_lectura_ = std::string("3.9 · ") + lector_pedido_ + " · " + ch_->descripcion() + " · ctx " + std::to_string(ch_->contexto());
        cargar_velocidades();
        if (!forzado && n_llama_ >= 2 && n_cece_ >= 2 && vel_cece_ > 1.15 * vel_llama_) {
            lee_propio_ya_ = true;  // medido otras veces: el propio lee más rápido en este equipo
            return;
        }
        uint64_t ram_total = 0, ram_libre = 0;
        leer_ram(ram_total, ram_libre);
        if (!forzado && ram_libre > 0 && (double) m.bytes_total > (double) ram_libre * 0.9) return;  // auto: leería el disco
        const int hilos = p.cp.n_threads_batch > 0 ? p.cp.n_threads_batch : p.cp.n_threads;
        // 1) ik_llama.cpp.  ⚡ Si sobra RAM (el modelo cabe dos veces y algo), lee con su copia reordenada (como llama.cpp).
        const char * sin_reordenar = std::getenv("CECE_IK_SIN_REORDENAR");
        const bool reordenar = !(sin_reordenar && *sin_reordenar && *sin_reordenar != '0') && ram_libre > 0 &&
                               (double) m.bytes_total * 2.2 < (double) ram_libre;
        std::string no_ik;
        if (!probar_ik) no_ik = "";
        else if (!bik.ok) no_ik = bik.motivo;
        else if (!lector_ik_sabe(m.arch)) no_ik = "aún no pasa la memoria de " + m.arch + " entre motores";
        else if (!ik_comprobado(m, no_ik, reordenar)) {
            // (no_ik dice por qué: ya se probó antes con este modelo)
        } else {
            auto l = std::make_unique<LectorIk>();
            const auto & hp = ch_->modelo().hp();
            const int ventana = std::max(0, hp.ssm_conv - 1), hv = hp.ssm_dt_rango > 0 ? hp.ssm_interno / hp.ssm_dt_rango : 0;
            if (l->abrir(m.archivos.at(0), ch_->contexto(), hilos, oc.lote > 0 ? oc.lote : 512, ventana, hv, reordenar, no_ik)) {
                double dif = 0;
                if (validar_ik(*l, m, no_ik, dif)) lector_ = std::move(l);
            }
        }
        // 2) llama.cpp, solo si se pide (--leer llama): si ik_llama.cpp no puede, lee el propio, nunca llama.cpp.
        if (!lector_ && oc.leer != "llama") {
            const std::string por_que = no_ik.empty() ? std::string() : "ik_llama.cpp: " + no_ik;
            if (oc.leer_pedido && !por_que.empty()) aviso_leer_ = "--leer " + oc.leer + ": " + por_que + "; lee el motor propio";
            else nota_leer_ = por_que;
            return;
        }
        if (!lector_) {
            std::string no_llama;
            if (ch_->recurrente()) no_llama = "llama.cpp no pasa el estado de las capas recurrentes";
            else if (!lector_llama_sabe(m.arch)) no_llama = "llama.cpp tampoco sabe con " + m.arch;
            else {
                // Reordenar los pesos para la CPU (como hace llama.cpp) solo si sobra RAM para la copia.
                const bool reordenar = ram_libre == 0 || (double) m.bytes_total * 2.2 < (double) ram_libre;
                auto l = std::make_unique<LectorLlama>();
                if (l->abrir(m.archivos.at(0), ch_->contexto(), hilos, reordenar, no_llama)) lector_ = std::move(l);
            }
            const std::string ik = no_ik.empty() ? "" : "ik_llama.cpp: " + no_ik;
            if (!lector_) {
                const std::string por_que = (ik.empty() ? "" : ik + " · ") + no_llama;
                if (oc.leer_pedido) aviso_leer_ = "--leer " + oc.leer + ": " + por_que + "; lee el motor propio";
                else nota_leer_ = por_que;
                return;
            }
            if (!ik.empty()) {
                if (oc.leer == "ik" && oc.leer_pedido) aviso_leer_ = "--leer ik: " + ik + "; lee llama.cpp";
                else nota_leer_ = ik;
            }
            if (lector_pedido_ != "llama.cpp") {  // ik no pudo: se mide de nuevo, ahora con llama.cpp
                lector_pedido_ = "llama.cpp";
                firma_lectura_ = std::string("3.9 · llama.cpp · ") + ch_->descripcion() + " · ctx " + std::to_string(ch_->contexto());
                vel_llama_ = vel_cece_ = 0;
                n_llama_ = n_cece_ = 0;
                cargar_velocidades();
            }
        }
        modo_leer_ = forzado ? (std::string(lector_->nombre()) == "ik_llama.cpp" ? "ik" : "llama") : "auto";
        ch_->usar_lector([this](const std::vector<int32_t> & pr, int desde, int hasta, nucleo::Estado & st) {
            if (modo_leer_ == "cece") return false;
            if (modo_leer_ == "auto") {
                const bool largo = hasta - desde >= 64;
                if (largo && (n_llama_ < 2 || n_cece_ < 2)) {
                    // Midiendo: se turnan (llama.cpp, el propio, llama.cpp, el propio) hasta tener dos de cada uno.
                    if (n_cece_ < n_llama_) return false;
                } else if (vel_llama_ > 0 && vel_cece_ > 0) {
                    // Lee el más rápido; cada 12 lecturas prueba el otro por si ha cambiado (gráfica, prompts largos...).
                    const bool llama_mejor = vel_llama_ >= vel_cece_;
                    const bool probar = largo && ++lecturas_ % 12 == 0;
                    if (llama_mejor == probar) return false;
                } else if (!largo) {
                    return false;  // prompts cortos sin medidas: el propio (abrir la lectura de llama.cpp no compensa)
                }
            }
            if (lector_->leer(pr, desde, hasta, st)) { fallos_lector_ = 0; return true; }
            // No pudo (formato inesperado, sin sitio...): lee el propio; tras 3 fallos seguidos se deja de intentar.
            aviso_leer_ = std::string(lector_->nombre()) + " no pudo leer el prompt (" + lector_->motivo() + "): lee el motor propio";
            if (std::getenv("CECE_DEPURAR")) std::fprintf(stderr, "[lector] %s\n", aviso_leer_.c_str());
            if (++fallos_lector_ >= 3) modo_leer_ = "cece";
            return false;
        }, modo_leer_ == "auto" ? 16 : 1);  // leyendo siempre de fuera: todos los tokens, también los mensajes cortos
    }

    void apuntar_lectura(const nucleo::ResultadoCharla & x) {
        if (x.leidos < 64) return;
        // La segunda medida sustituye a la primera (caché fría); luego, media móvil.
        auto media = [](double & v, int & n, double nuevo) {
            v = n <= 1 ? nuevo : v * 0.6 + nuevo * 0.4;
            ++n;
        };
        if (x.lector_externo) { if (lector_ && lector_->tok_s() > 0) media(vel_llama_, n_llama_, lector_->tok_s()); }
        else if (lector_ && x.lectura_tok_s > 0) media(vel_cece_, n_cece_, x.lectura_tok_s);
        guardar_velocidades();
    }
    bool lee_propio_ya_ = false;

  public:
    // Por qué --leer auto lee con el propio sin probar llama.cpp (ya se midió antes en este equipo).
    bool lectura_ya_medida() const { return lee_propio_ya_; }
};

}  // namespace cece
