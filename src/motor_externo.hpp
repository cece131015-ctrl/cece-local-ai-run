// motor_externo.hpp - motor externo: llama.cpp pasa a ser solo el respaldo.
// Un motor CUDA/HIP externo (MIT; créditos en nucleo/AVISOS.md) corre Qwen3.x (qwen35 / qwen35moe / qwen36), Hy4-Flash e Inkling.
//   Aquí se le arranca su servidor (terminal/serve/server.py --engine strata) y se le habla con la API OpenAI
// (/v1/chat/completions en streaming), así que no hace falta enlazar nada.
// Hace falta: una copia de ese motor (CECE_EXTERNO_DIR) ya preparada con su ./setup.sh, que escribe su .json de configuración
// (CECE_EXTERNO_CONFIG o --externo-config), Python y curl.  Sin eso, o con otra arquitectura, sigue el motor propio / llama.cpp.
// NO PROBADO con una instalación real del motor externo (aquí no hay GPU ni copia compilada): ver README.
#pragma once

#include "motor.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

namespace cece {

struct OpcionesExterno {
    std::string dir, config;   // carpeta del motor externo y su .json de configuración
    int puerto = 8765;
    int espera_s = 600;        // cargar el modelo tarda minutos
};

inline bool motor_externo_sabe(const InfoModelo & m) {
    static const char * const a[] = {"qwen35", "qwen35moe", "qwen36", "qwen3next", "hy4", "hy4flash", "hunyuan", "inkling", "inkling2"};
    for (const char * x : a) if (m.arch == x) return true;
    return false;
}

inline OpcionesExterno opciones_externo_entorno() {
    OpcionesExterno o;
    if (const std::string d = entorno("CECE_EXTERNO_DIR"); !d.empty()) o.dir = d;
    if (const std::string c = entorno("CECE_EXTERNO_CONFIG"); !c.empty()) o.config = c;
    if (const std::string p = entorno("CECE_EXTERNO_PUERTO"); !p.empty()) o.puerto = std::max(1024, std::atoi(p.c_str()));
    return o;
}

// ¿Hay una copia del motor externo lista para usar?
inline bool externo_disponible(const OpcionesExterno & o, std::string * por_que = nullptr) {
    std::error_code ec;
    if (o.dir.empty() || !fs::exists(ruta(o.dir) / "terminal" / "serve" / "server.py", ec)) {
        if (por_que) *por_que = "I can't find the external engine (CECE_EXTERNO_DIR or --external-dir pointing to its folder)";
        return false;
    }
    if (o.config.empty() || !fs::exists(ruta(o.config), ec)) {
        if (por_que) *por_que = "the configuration .json its ./setup.sh writes is missing (CECE_EXTERNO_CONFIG or --external-config)";
        return false;
    }
    return true;
}

class MotorExterno {
  public:
    bool ve_imagenes() const { return false; }
    Muestreo muestreo;

    ~MotorExterno() { parar(); }

    uint32_t contexto() const { return ctx_; }
    int tokens_de(const std::string & t) const { return (int) (t.size() + 3) / 4; }
    bool especulativa() const { return false; }
    const std::string & aviso_especulativa() const { return aviso_; }
    std::string descripcion() const { return "External engine at 127.0.0.1:" + std::to_string(o_.puerto); }
    void rehacer_muestreo() {}
    bool tiene_expertos() const { return false; }
    bool usa_cocina() const { return false; }
    std::string estadisticas() const { return ""; }
    std::string huella_estado() const { return "externo"; }
    bool guardar_estado(const fs::path &) { return false; }
    size_t cargar_estado(const fs::path &) { return 0; }
    bool guardar_estado_ram(std::vector<uint8_t> &, size_t) { return false; }
    size_t cargar_estado_ram(const std::vector<uint8_t> &) { return 0; }

    bool cargar(const InfoModelo & m, Plan & p, std::string & err, const OpcionesExterno & o) {
        o_ = o;
        ctx_ = (uint32_t) std::max(512, p.cp.n_ctx > 0 ? (int) p.cp.n_ctx : 8192);
        if (!externo_disponible(o_, &err)) return false;
        (void) m;
        // El servidor queda en segundo plano; se para al salir (parar()).
        const std::string cmd =
#ifdef _WIN32
            "cd /d \"" + o_.dir + "\" && start /B \"\" python terminal\\serve\\server.py --engine strata --config \"" + o_.config +
            "\" --port " + std::to_string(o_.puerto) + " > NUL 2>&1";
#else
            "cd '" + o_.dir + "' && (nohup python3 terminal/serve/server.py --engine strata --config '" + o_.config + "' --port " +
            std::to_string(o_.puerto) + " > /dev/null 2>&1 & echo $! > /tmp/cece-externo.pid)";
#endif
        if (ejecutar_orden(cmd) != 0) { err = "couldn't start the external engine's server"; return false; }
        arrancado_ = true;
        const auto t0 = std::chrono::steady_clock::now();
        while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < o_.espera_s) {
            if (hay_que_parar()) { parar(); err = "loading interrupted"; return false; }
            if (salud()) return true;
            std::this_thread::sleep_for(std::chrono::seconds(2));
        }
        parar();
        err = "The external engine didn't answer in time (missing memory, CUDA or the model in the config?)";
        return false;
    }

    Respuesta responder(const std::vector<Mensaje> & mensajes, const std::string & sistema, const NivelPensar & nivel,
                        int max_tokens, int & olvidados) {
        Respuesta r;
        olvidados = 0;
        std::string msgs;
        auto esc = [](const std::string & s) {
            std::string o;
            for (unsigned char c : s) {
                switch (c) {
                    case '"': o += "\\\""; break;
                    case '\\': o += "\\\\"; break;
                    case '\n': o += "\\n"; break;
                    case '\r': o += "\\r"; break;
                    case '\t': o += "\\t"; break;
                    default:
                        if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
                        else o += (char) c;
                }
            }
            return o;
        };
        if (!sistema.empty()) msgs += "{\"role\":\"system\",\"content\":\"" + esc(sistema) + "\"}";
        for (const auto & m : mensajes) {
            if (!msgs.empty()) msgs += ",";
            msgs += "{\"role\":\"" + esc(m.rol) + "\",\"content\":\"" + esc(m.texto) + "\"}";
        }
        char num[160];
        std::snprintf(num, sizeof num, "\"temperature\":%.3f,\"top_p\":%.3f,\"max_tokens\":%d,\"stream\":true", muestreo.temp, muestreo.top_p,
                      max_tokens);
        const std::string cuerpo = "{\"messages\":[" + msgs + "]," + num + "}";
        const fs::path peticion = fs::temp_directory_path() / "cece-externo-peticion.json";
        const std::string ruta = ruta_txt(peticion);
        if (!escribir_archivo(peticion, cuerpo)) { r.error = "couldn't write the request"; return r; }
        const std::string cmd = "curl -sN -H \"Content-Type: application/json\" --data-binary @\"" + ruta + "\" http://127.0.0.1:" +
                                std::to_string(o_.puerto) + "/v1/chat/completions";
        FILE * p = abrir_proceso(cmd, "r");
        if (!p) { r.error = "couldn't talk to the external engine (is curl installed?)"; return r; }
        (void) nivel;
        g_parar = false;
        g_generando = true;
        const auto t0 = std::chrono::steady_clock::now();
        std::string linea;
        char b[4096];
        while (std::fgets(b, sizeof b, p)) {
            linea = b;
            if (hay_que_parar()) { r.parada = true; break; }
            const size_t i = linea.find("\"content\":\"");
            if (linea.rfind("data:", 0) != 0 || i == std::string::npos) continue;
            const std::string t = cadena_json(linea, i + 11);
            if (!g_callado && !al_destino(t, false)) {
                std::printf("%s", t.c_str());
                std::fflush(stdout);
            }
            r.texto += t;
            ++r.tokens;
        }
        cerrar_proceso(p);
        g_generando = false;
        r.segundos = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        r.tok_s = r.segundos > 0 ? r.tokens / r.segundos : 0;
        if (r.texto.empty() && !r.parada) r.error = "The external engine returned no text";
        return r;
    }

    Respuesta medir(int, int, bool) {
        Respuesta r;
        r.error = "bench with the external engine: use its own measuring tool (terminal/), it isn't wired here";
        return r;
    }

  private:
    // Lee una cadena JSON desde `i` (justo después de la comilla de apertura) hasta su comilla de cierre, con todos los
    // escapes: \uXXXX (también los pares sustitutos de los emojis), \n, \t, \r, \b, \f, \/, \" y \\.
    // Los servidores en Python suelen mandar los acentos así (ensure_ascii), y sin esto saldrían como «u00e1».
    static std::string cadena_json(const std::string & s, size_t i) {
        std::string t;
        auto hex4 = [&](size_t k, uint32_t & v) {
            if (k + 4 > s.size()) return false;
            v = 0;
            for (size_t j = k; j < k + 4; ++j) {
                const char c = s[j];
                v = v * 16 + (uint32_t) (c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99);
                if (v > 0xFFFF) return false;
            }
            return true;
        };
        auto utf8 = [&](uint32_t c) {
            if (c < 0x80) t += (char) c;
            else if (c < 0x800) { t += (char) (0xC0 | (c >> 6)); t += (char) (0x80 | (c & 0x3F)); }
            else if (c < 0x10000) { t += (char) (0xE0 | (c >> 12)); t += (char) (0x80 | ((c >> 6) & 0x3F)); t += (char) (0x80 | (c & 0x3F)); }
            else { t += (char) (0xF0 | (c >> 18)); t += (char) (0x80 | ((c >> 12) & 0x3F)); t += (char) (0x80 | ((c >> 6) & 0x3F)); t += (char) (0x80 | (c & 0x3F)); }
        };
        for (size_t k = i; k < s.size() && s[k] != '"'; ++k) {
            if (s[k] != '\\' || k + 1 >= s.size()) { t += s[k]; continue; }
            const char c = s[++k];
            switch (c) {
                case 'n': t += '\n'; break;
                case 't': t += '\t'; break;
                case 'r': t += '\r'; break;
                case 'b': t += '\b'; break;
                case 'f': t += '\f'; break;
                case 'u': {
                    uint32_t v = 0;
                    if (!hex4(k + 1, v)) { t += 'u'; break; }
                    k += 4;
                    if (v >= 0xD800 && v <= 0xDBFF && k + 6 < s.size() && s[k + 1] == '\\' && s[k + 2] == 'u') {
                        uint32_t w = 0;
                        if (hex4(k + 3, w) && w >= 0xDC00 && w <= 0xDFFF) { v = 0x10000 + ((v - 0xD800) << 10) + (w - 0xDC00); k += 6; }
                    }
                    utf8(v);
                    break;
                }
                default: t += c;  // \" \\ \/
            }
        }
        return t;
    }

    OpcionesExterno o_;
    uint32_t ctx_ = 0;
    std::string aviso_;
    bool arrancado_ = false;

    bool salud() const {
#ifdef _WIN32
        const char * nulo = "NUL";
#else
        const char * nulo = "/dev/null";
#endif
        const std::string c = std::string("curl -s -o ") + nulo + " -w \"%{http_code}\" http://127.0.0.1:" + std::to_string(o_.puerto) + "/health";
        FILE * p = abrir_proceso(c, "r");
        if (!p) return false;
        char b[16] = {0};
        const size_t n = std::fread(b, 1, sizeof b - 1, p);
        cerrar_proceso(p);
        return n >= 3 && b[0] == '2';
    }
    void parar() {
        if (!arrancado_) return;
        arrancado_ = false;
        int rc = 0;
#ifdef _WIN32
        rc = ejecutar_orden(("for /f \"tokens=5\" %a in ('netstat -ano ^| findstr :" + std::to_string(o_.puerto) + "') do taskkill /F /PID %a > NUL 2>&1").c_str());
#else
        rc = ejecutar_orden("kill $(cat /tmp/cece-externo.pid) > /dev/null 2>&1");
#endif
        (void) rc;  // si ya no estaba en marcha, no pasa nada
    }
};

}  // namespace cece
