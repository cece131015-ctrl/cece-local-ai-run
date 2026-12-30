// motor_remoto.hpp - modelos por API key: OpenAI, Anthropic, Google (Gemini), Kimi (Moonshot) y DeepSeek.
// Misma interfaz que los otros motores: el chat, los plugins, la memoria, los chats guardados y los niveles de
// razonamiento (bajo, medio, alto, extra, max, xmax, personalizado, un número) funcionan igual que con un modelo local.
//
//   cece-local-ai-run chat openai:gpt-5.5 --pensar medio
//   cece-local-ai-run chat anthropic:claude-sonnet-5-5 --pensar extra
//   cece-local-ai-run chat google:gemini-3.1-pro-preview --pensar alto
//   cece-local-ai-run chat kimi:kimi-k3 --pensar max · cece-local-ai-run chat --proveedor deepseek --pensar bajo
//
// Cómo se traduce cada nivel (el nivel manda los tokens de razonamiento como mucho; cada API lo pide a su manera):
//   · Anthropic: modelos nuevos (4.7 en adelante) thinking adaptativo + output_config.effort (low, medium, high, xhigh, max);
//     modelos viejos (4.5 y anteriores) thinking con budget_tokens = los tokens del nivel.
//   · OpenAI: reasoning_effort (low, medium, high, xhigh, max) y max_completion_tokens.
//   · Google: thinkingLevel (Gemini 3 y 4) o thinkingBudget = los tokens del nivel (Gemini 2.5).
//   · Kimi y DeepSeek: reasoning_effort (low, high, max) y thinking enabled/disabled.
//   · Además, si la API deja ver el razonamiento (Anthropic, Google, Kimi, DeepSeek) y se pasa del presupuesto del nivel,
//     se corta, se le dice al modelo lo que había pensado y responde (igual que el cierre del razonamiento local).
// Si una API rechaza un parámetro (un modelo que no admite «xhigh», por ejemplo), se baja un escalón o se quita y se
// avisa; así los modelos nuevos que salgan siguen funcionando aunque cambien sus parámetros.
//
// La clave: variable de entorno (OPENAI_API_KEY, ANTHROPIC_API_KEY, GEMINI_API_KEY o GOOGLE_API_KEY, MOONSHOT_API_KEY
// o KIMI_API_KEY, DEEPSEEK_API_KEY) o la que guarda «cece-local-ai-run claves poner PROVEEDOR» (claves.json, solo tuyo).
// Nunca va en la orden de curl (se vería en la lista de procesos): se escribe en un archivo temporal privado que se
// borra al terminar.  Las peticiones las hace curl, como las descargas: no hace falta enlazar OpenSSL.
#pragma once

#include "motor.hpp"
#include "compactar.hpp"
#include "equipo.hpp"
#include "herramientas_nube.hpp"
#include "proveedores.hpp"
#include "uso_ia.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <memory>

#if !defined(_WIN32)
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace cece {

// ------------------------------------------------------------------ niveles → cada API
// 0 bajo · 1 medio · 2 alto · 3 extra · 4 max (también xmax, sin límite, y los números según el tamaño).
inline int escala_nivel(const NivelPensar & n) {
    if (!n.activo()) return 0;
    if (n.xmax()) return 4;
    const int p = n.presupuesto();
    if (p < 0) return 4;
    return p <= NivelPensar::kBajo ? 0 : p <= NivelPensar::kMedio ? 1 : p <= NivelPensar::kAlto ? 2 : p <= NivelPensar::kExtra ? 3 : 4;
}

// 📌 Para que el motor rápido no lea dos veces lo mismo: cuántas letras del principio de las instrucciones no cambian nunca (las guarda ya
// leídas en el disco), de qué charla es, si es un recado (el título, las notas) y el nivel de la charla: el nivel va escrito al principio
// de todo, así que un recado sin pensar lleva el de su charla, o habría que leerla entera otra vez.
struct YaLeido {
    size_t fijas = 0;
    std::string charla, nivel;
    bool recado = false;
};
inline thread_local const YaLeido * g_ya_leido = nullptr;

// ☁️ Sin elegir nivel, un modelo por API piensa lo justo (ajuste «pensar-nube»).  El de los modelos de este equipo («pensar») no vale
// aquí: con «xmax» cada respuesta tardaría minutos y se comería los tokens por minuto del plan.
inline NivelPensar nivel_nube(const std::string & ajuste) {
    NivelPensar n;
    n.nombre = "medio";
    if (NivelPensar::valido(ajuste) && ajuste != "personalizado") n.nombre = ajuste;
    else n.automatico = true;
    return n;
}

inline bool empieza_con_alguno(const std::string & m, std::initializer_list<const char *> l) {
    for (const char * x : l) if (empieza(m, x)) return true;
    return false;
}
inline bool contiene_alguno(const std::string & m, std::initializer_list<const char *> l) {
    for (const char * x : l) if (contiene(m, x)) return true;
    return false;
}

// Modelos de OpenAI que razonan (el resto no admite reasoning_effort).
inline bool openai_razona(const std::string & m_in) {
    const std::string m = minus(m_in);
    if (contiene(m, "-chat")) return false;  // gpt-5-chat-latest y parecidos no razonan
    if (m.size() >= 2 && m[0] == 'o' && m[1] >= '1' && m[1] <= '9') return true;   // o1, o3, o4-mini…
    return empieza(m, "gpt-") && std::atof(m.c_str() + 4) >= 5.0;                   // gpt-5 en adelante (también los que salgan)
}
// Claude 4.5 y anteriores piden thinking con presupuesto; de la 4.7 en adelante, adaptativo (la 4.6 admite los dos).
inline bool anthropic_manual(const std::string & m_in) {
    const std::string m = minus(m_in);
    return contiene_alguno(m, {"claude-3-", "-4-5", "-4-1", "claude-sonnet-4-2", "claude-opus-4-2", "claude-sonnet-4-0", "claude-opus-4-0"});
}
// Gemini: número de versión del nombre (gemini-3.1-pro → 3.1).
inline double gemini_version(const std::string & m_in) {
    std::string m = minus(m_in);
    if (empieza(m, "models/")) m = m.substr(7);
    return empieza(m, "gemini-") ? std::atof(m.c_str() + 7) : 0.0;
}

// Lo que se ha ido cambiando en una petición porque la API la rechazó.
struct Retoques {
    bool sin_stream_opts = false, sin_esfuerzo = false, sin_thinking = false, sin_temp = false, sin_nivel_google = false;
    int bajar = 0;               // escalones que se han bajado en el esfuerzo
    int dividir_tope = 1;        // el tope de tokens se divide entre esto
    int forzar_modo = 0;         // Anthropic: 1 = manual, 2 = adaptativo
    bool sin_formato = false;    // Groq: sin reasoning_format
    int tope_minuto = 0;         // la salida que deja el límite de tokens por minuto (0: sin límite)
    bool tope_nuevo = false;     // el tope se llama max_completion_tokens en vez de max_tokens
    bool sin_tope = false;       // ninguno de los dos
    bool cierre = false;         // petición para cerrar un razonamiento cortado
    int otra_llamada = 0;        // veces que la llamada a una herramienta le salió mal a la empresa y se ha repetido
};

struct Peticion {
    std::string modelo, sistema;
    struct Turno {
        std::string rol, texto, razon;  // rol: user o assistant; razon: lo que razonó (Kimi y DeepSeek lo quieren de vuelta)
        std::vector<std::string> imagenes;  // 🖼 imágenes en base64
        std::vector<std::string> tipos;     // su tipo (image/png, image/jpeg…), uno por imagen
        std::string tipo(size_t i) const { return i < tipos.size() && !tipos[i].empty() ? tipos[i] : "image/png"; }
    };
    std::vector<Turno> mensajes;
    int escala = 2;
    bool pensar = true;
    int presupuesto = -1;        // tokens de razonamiento (-1 sin límite)
    int tope = 8192;             // tokens de salida como mucho
    bool tope_del_usuario = false;
    bool enviar_temp = false;
    float temp = 0.7f;
    float top_p = 0.95f, min_p = 0.05f;  // (los usa el servidor local de ik_llama.cpp)
    bool sin_cache = false;              // (bench: leer el prompt entero cada vez)
    float presencia = 0.0f;              // 🔁 presence_penalty (servidores locales)
    int top_k = 40;
    std::vector<std::string> esfuerzos;  // los niveles que admite la plantilla del modelo (motores locales; vacío: cualquiera)
    const HerramientasNube * herramientas = nullptr;  // 🧰 aparte, como las pide la empresa (nullptr: no hay, o van en el texto)
    Retoques ret;
};

// ¿Es una de las que solo se sabe que hablan como OpenAI?  (A las otras se les manda justo lo que admite cada una.)
inline bool es_generica(const Proveedor & p) {
    const std::string id = p.id;
    if (p.forma != FormaApi::OpenAI) return false;
    for (const char * x : {"openai", "kimi", "deepseek", "groq", "ik", "magnitude", "fast"}) if (id == x) return false;
    return true;
}

// Esfuerzo que se manda: la lista va del que toca hacia abajo; pasada la lista, no se manda.
inline std::string esfuerzo_para(const Proveedor & p, const Peticion & q, const std::string & modelo) {
    if (q.ret.sin_esfuerzo) return "";
    std::vector<std::string> c;
    const int e = q.escala;
    if (p.forma == FormaApi::Anthropic) {
        static const char * n[] = {"low", "medium", "high", "xhigh", "max"};
        for (int i = e; i >= std::min(e, 2); --i) c.push_back(n[i]);
        if (e < 2) c = {n[e]};
        if (q.ret.cierre) c = {"low"};
    } else if (std::string(p.id) == "openai") {
        static const char * n[] = {"low", "medium", "high", "xhigh", "max"};
        if (!q.pensar || q.ret.cierre) c = {q.ret.cierre ? "low" : "none", "minimal", "low"};
        else {
            for (int i = e; i >= std::min(e, 2); --i) c.push_back(n[i]);
            if (e < 2) c = {n[e]};
        }
    } else if (std::string(p.id) == "ik" || std::string(p.id) == "magnitude" || std::string(p.id) == "fast") {
        // Los motores locales: el que toca o el más cercano que admita la plantilla; si aun así lo rechaza, otros y, al final, ninguno.
        static const char * n[] = {"low", "medium", "high", "xhigh", "max"};
        const int tope = std::string(p.id) == "ik" ? 2 : 3;
        c = {esfuerzo_admitido(q.esfuerzos, n[std::clamp(e, 0, tope)])};
        for (const char * x : {"high", "low"})
            if (c[0] != x) c.push_back(x);
    } else if (std::string(p.id) == "groq") {
        // Groq: gpt-oss admite low, medium y high y no se apaga; Muse, además, xhigh; Qwen se puede apagar (none).  Los demás, nada.
        const std::string m = minus(modelo);
        const bool apaga = contiene(m, "qwen"), muse = contiene(m, "muse");
        if (!apaga && !muse && !contiene(m, "gpt-oss")) return "";
        static const char * n[] = {"low", "medium", "high", "xhigh"};
        if (!q.pensar || q.ret.cierre) c = {apaga ? "none" : "low"};
        else c = {n[std::clamp(e, 0, muse ? 3 : 2)], apaga ? "default" : "medium"};
    } else if (es_generica(p)) {
        // Las demás que hablan como OpenAI: solo a los modelos que se sabe que lo entienden (los otros razonan a su manera).
        if (!contiene(minus(modelo), "gpt-oss") && !openai_razona(modelo.substr(modelo.rfind('/') + 1))) return "";
        static const char * n[] = {"low", "medium", "high"};
        c = {!q.pensar || q.ret.cierre ? "low" : n[std::clamp(e, 0, 2)]};
    } else {  // Kimi y DeepSeek: low, high, max
        if (!q.pensar || q.ret.cierre) c = {"low"};
        else c = e >= 4 ? std::vector<std::string>{"max", "high"} : e >= 2 ? std::vector<std::string>{"high"} : std::vector<std::string>{"low"};
    }
    (void) modelo;
    return q.ret.bajar < (int) c.size() ? c[(size_t) q.ret.bajar] : "";
}

using json = nlohmann::ordered_json;

// Los proveedores que son un servidor en este equipo (ik_llama.cpp, Magnitude, Fast Motor): sin clave, con muestreo del modelo.
inline bool es_motor_local(const char * id) { return id && (std::string(id) == "ik" || std::string(id) == "magnitude" || std::string(id) == "fast"); }

// El cuerpo de la petición (JSON) de cada API.
inline json cuerpo_openai(const Proveedor & p, const Peticion & q) {
    const std::string id = p.id, m = minus(q.modelo);
    json j;
    j["model"] = q.modelo;
    json msgs = json::array();
    if (!q.sistema.empty()) msgs.push_back({{"role", "system"}, {"content", q.sistema}});
    PasoHerramientas paso;
    int llamadas = 0;
    std::string detras;
    bool con_detras = false;  // (el mensaje de los resultados ya ha ido: de él queda lo que decía además)
    for (size_t k = 0; k < q.mensajes.size(); ++k) {
        const auto & x0 = q.mensajes[k];
        Peticion::Turno solo;
        if (con_detras) {
            con_detras = false;
            if (detras.empty() && x0.imagenes.empty()) continue;
            solo = x0;
            solo.texto = detras.empty() ? "(what the tool shows)" : detras;
        } else if (q.herramientas && x0.rol == "assistant" && k + 1 < q.mensajes.size() && paso_con_herramientas(x0.texto, q.mensajes[k + 1].texto, paso)) {
            json t = {{"role", "assistant"}, {"content", paso.dicho}, {"tool_calls", json::array()}};
            if (!x0.razon.empty() && id != "openai" && id != "groq" && !es_generica(p)) t["reasoning_content"] = x0.razon;
            const int desde = llamadas;
            for (const auto & ll : paso.llamadas)
                t["tool_calls"].push_back({{"id", id_de_llamada(++llamadas)}, {"type", "function"}, {"function", {{"name", nombre_api(ll.nombre)}, {"arguments", ll.args.dump(-1, ' ', false, jsonv::error_handler_t::replace)}}}});
            msgs.push_back(t);
            for (size_t i = 0; i < paso.resultados.size(); ++i) msgs.push_back({{"role", "tool"}, {"tool_call_id", id_de_llamada(desde + (int) i + 1)}, {"content", paso.resultados[i]}});
            detras = paso.detras;
            con_detras = true;
            continue;
        }
        const Peticion::Turno & x = solo.rol.empty() ? x0 : solo;
        json t = {{"role", x.rol}, {"content", x.texto}};
        if (!x.imagenes.empty()) {
            json c = json::array({{{"type", "text"}, {"text", x.texto}}});
            for (size_t i = 0; i < x.imagenes.size(); ++i)
                c.push_back({{"type", "image_url"}, {"image_url", {{"url", "data:" + x.tipo(i) + ";base64," + x.imagenes[i]}}}});
            t["content"] = c;
        }
        if (x.rol == "assistant" && !x.razon.empty() && id != "openai" && id != "groq" && !es_generica(p)) t["reasoning_content"] = x.razon;
        msgs.push_back(t);
    }
    j["messages"] = msgs;
    if (q.herramientas) {
        j["tools"] = json::array();
        for (const auto & h : q.herramientas->hs)
            j["tools"].push_back({{"type", "function"}, {"function", {{"name", nombre_api(h.nombre)}, {"description", h.descripcion}, {"parameters", json::parse(h.parametros.dump())}}}});
    }
    j["stream"] = true;
    if (!q.ret.sin_stream_opts) j["stream_options"] = {{"include_usage", true}};
    int tope = std::max(256, q.tope / std::max(1, q.ret.dividir_tope));
    bool piensa = q.pensar && !q.ret.cierre;
    if (id == "openai") {
        const bool razona = openai_razona(q.modelo);
        j["max_completion_tokens"] = tope;
        if (razona) {
            const std::string e = esfuerzo_para(p, q, q.modelo);
            if (!e.empty()) j["reasoning_effort"] = e;
        } else if (q.enviar_temp && !q.ret.sin_temp) {
            j["temperature"] = q.temp;
        }
    } else if (id == "deepseek") {
        if (!q.ret.sin_thinking) j["thinking"] = {{"type", piensa ? "enabled" : "disabled"}};
        if (piensa) {
            const std::string e = esfuerzo_para(p, q, q.modelo);
            if (!e.empty()) j["reasoning_effort"] = e;
        }
        if (!piensa && q.enviar_temp && !q.ret.sin_temp) j["temperature"] = q.temp;
        // Con razonamiento, el tope deja sitio de sobra: quien corta el razonamiento es el presupuesto del nivel.
        if (piensa && !q.tope_del_usuario) tope = std::max(tope, 16000);
        j["max_tokens"] = tope;
    } else if (id == "groq") {
        const std::string e = esfuerzo_para(p, q, q.modelo);
        if (!e.empty()) j["reasoning_effort"] = e;
        // (sin esto, los que razonan lo meten en la respuesta entre <think>; gpt-oss no lo admite y ya lo da aparte)
        if (contiene_alguno(m, {"qwen", "muse", "minimax", "deepseek", "glm", "kimi"}) && !q.ret.sin_formato) j["reasoning_format"] = "parsed";
        // El tope solo si alguien lo puso: cada modelo tiene su máximo, y el plan gratis cuenta los tokens por minuto.
        if (q.tope < 32000 || q.ret.dividir_tope > 1 || q.ret.tope_minuto > 0)
            j["max_completion_tokens"] = q.ret.tope_minuto > 0 ? std::min(tope, q.ret.tope_minuto) : q.tope_del_usuario ? std::max(1, q.tope) : tope;
        if (q.enviar_temp && !q.ret.sin_temp) j["temperature"] = q.temp;
    } else if (es_generica(p)) {
        // Lo mínimo que entienden todas: el modelo, los mensajes y, si hace falta, un tope.
        const std::string e = esfuerzo_para(p, q, q.modelo);
        if (!e.empty()) j["reasoning_effort"] = e;
        if (!q.ret.sin_tope && (q.tope < 32000 || q.ret.dividir_tope > 1 || q.ret.tope_minuto > 0))
            j[q.ret.tope_nuevo ? "max_completion_tokens" : "max_tokens"] = q.ret.tope_minuto > 0 ? std::min(tope, q.ret.tope_minuto) : q.tope_del_usuario ? std::max(1, q.tope) : tope;
        if (q.enviar_temp && !q.ret.sin_temp) j["temperature"] = q.temp;
    } else if (id == "ik") {
        // ⚡ El servidor local de ik_llama.cpp: el razonamiento se enciende y se apaga con la plantilla del modelo, el
        // muestreo va siempre (es el del modelo, no el de un proveedor) y se reutiliza lo ya leído del prompt.
        // (Qwen4 y otras plantillas nuevas también entienden «reasoning_effort»: low, medium o high)
        j["chat_template_kwargs"] = {{"enable_thinking", piensa}};
        if (piensa) {
            if (const std::string e = esfuerzo_para(p, q, q.modelo); !e.empty()) j["chat_template_kwargs"]["reasoning_effort"] = e;
        } else if (!q.esfuerzos.empty() && !q.ret.sin_esfuerzo) {  // (Muse Glimmer no se apaga y, sin decir nada, razona al máximo)
            j["chat_template_kwargs"]["reasoning_effort"] = q.esfuerzos.front();
        }
        j["temperature"] = q.temp;
        j["top_p"] = q.top_p;
        j["top_k"] = q.top_k;
        j["min_p"] = q.min_p;
        if (q.presencia != 0.0f) j["presence_penalty"] = q.presencia;
        j["cache_prompt"] = !q.sin_cache;
        if (piensa && !q.tope_del_usuario) tope = std::max(tope, 16000);
        j["max_tokens"] = q.tope_del_usuario ? std::max(1, q.tope) : tope;  // (--max: justo eso)
    } else if (id == "magnitude" || id == "fast") {
        // 🌋 🏁 Los servidores locales de Magnitude y Fast Motor: el razonamiento con su «reasoning_effort» normalizado (none, low, medium, high,
        // xhigh, max) y sin interruptores de la plantilla (los rechaza si van los dos).  Muestreo del modelo.
        std::string e = piensa ? esfuerzo_para(p, q, q.modelo) : q.ret.sin_esfuerzo ? "" : "none";
        if (id == "fast" && g_ya_leido) {
            if (g_ya_leido->fijas > 0) j["cece_base"] = std::min(g_ya_leido->fijas, q.sistema.size());
            if (!g_ya_leido->charla.empty()) j["cece_chat"] = g_ya_leido->charla;
            if (g_ya_leido->recado) j["cece_errand"] = true;
            NivelPensar suyo;
            suyo.nombre = g_ya_leido->nivel;
            if (!piensa && !e.empty() && !suyo.nombre.empty() && suyo.activo()) {
                Peticion otra;
                otra.escala = escala_nivel(suyo);
                otra.esfuerzos = q.esfuerzos;
                if (const std::string x = esfuerzo_para(p, otra, q.modelo); !x.empty() && x != "none") { e = x; j["cece_no_think"] = true; }
            }
        }
        if (!e.empty()) j["reasoning_effort"] = e;
        j["temperature"] = q.temp;
        j["top_p"] = q.top_p;
        j["top_k"] = q.top_k;
        j["min_p"] = q.min_p;
        if (q.presencia != 0.0f) j["presence_penalty"] = q.presencia;
        j["cache_prompt"] = !q.sin_cache;
        if (piensa && !q.tope_del_usuario) tope = std::max(tope, 16000);
        j["max_tokens"] = q.tope_del_usuario ? std::max(1, q.tope) : tope;
    } else {  // kimi
        if (contiene(m, "kimi-k3")) {
            const std::string e = esfuerzo_para(p, q, q.modelo);  // k3 razona siempre: «no» y el cierre piden lo mínimo
            if (!e.empty()) j["reasoning_effort"] = e;
        } else if (!contiene(m, "thinking") && !q.ret.sin_thinking) {
            j["thinking"] = {{"type", piensa ? "enabled" : "disabled"}};
        }
        if (piensa && !q.tope_del_usuario) tope = std::max(tope, 16000);  // lo que recomienda Kimi para no truncar
        j["max_tokens"] = tope;
    }
    return j;
}

inline json cuerpo_anthropic(const Proveedor & p, const Peticion & q) {
    json j;
    j["model"] = q.modelo;
    j["stream"] = true;
    const bool manual = q.ret.forzar_modo == 1 || (q.ret.forzar_modo == 0 && anthropic_manual(q.modelo));
    const bool piensa = q.pensar && !q.ret.cierre;
    int tope = std::max(1024, q.tope / std::max(1, q.ret.dividir_tope));
    if (!q.ret.sin_thinking) {
        if (manual) {
            if (piensa) {
                int presupuesto = q.presupuesto >= 0 ? q.presupuesto : 32000;
                presupuesto = std::max(1024, presupuesto);
                if (!q.tope_del_usuario) tope = std::max(tope, presupuesto + 1024);   // el presupuesto tiene que ser menor que el tope
                presupuesto = std::min(presupuesto, tope - 1);
                j["thinking"] = {{"type", "enabled"}, {"budget_tokens", std::max(1024, presupuesto)}};
            }
        } else {
            j["thinking"] = {{"type", piensa ? "adaptive" : "disabled"}};
        }
    }
    if (!manual && !q.ret.sin_esfuerzo) {
        const std::string e = esfuerzo_para(p, q, q.modelo);
        if (!e.empty()) j["output_config"] = {{"effort", e}};
    }
    j["max_tokens"] = tope;
    if (!q.sistema.empty()) j["system"] = q.sistema;
    json msgs = json::array();
    for (const auto & x : q.mensajes) {
        if (x.imagenes.empty()) { msgs.push_back({{"role", x.rol}, {"content", x.texto}}); continue; }
        json c = json::array({{{"type", "text"}, {"text", x.texto}}});
        for (size_t i = 0; i < x.imagenes.size(); ++i)
            c.push_back({{"type", "image"}, {"source", {{"type", "base64"}, {"media_type", x.tipo(i)}, {"data", x.imagenes[i]}}}});
        msgs.push_back({{"role", x.rol}, {"content", c}});
    }
    j["messages"] = msgs;
    // Con thinking, Anthropic exige la temperatura por defecto.
    if (q.enviar_temp && !q.ret.sin_temp && (!piensa || q.ret.sin_thinking)) j["temperature"] = std::min(1.0f, q.temp);
    return j;
}

inline json cuerpo_google(const Proveedor &, const Peticion & q) {
    json j;
    json cont = json::array();
    PasoHerramientas paso;
    bool resultados = false;
    for (size_t k = 0; k < q.mensajes.size(); ++k) {
        const auto & x = q.mensajes[k];
        if (q.herramientas && x.rol == "assistant" && k + 1 < q.mensajes.size() && paso_con_herramientas(x.texto, q.mensajes[k + 1].texto, paso)) {
            json partes = json::array();
            if (!paso.dicho.empty()) partes.push_back({{"text", paso.dicho}});
            bool primera = true;
            for (const auto & ll : paso.llamadas) {
                json f = {{"functionCall", {{"name", nombre_api(ll.nombre)}, {"args", ll.args.is_object() ? json::parse(ll.args.dump(-1, ' ', false, jsonv::error_handler_t::replace)) : json::object()}}}};
                if (primera && gemini_version(q.modelo) >= 3.0) f["thoughtSignature"] = FirmasGoogle::uno().de(FirmasGoogle::huella(ll.nombre, ll.args));
                primera = false;
                partes.push_back(f);
            }
            cont.push_back({{"role", "model"}, {"parts", partes}});
            resultados = true;
            continue;
        }
        json partes = json::array();
        if (resultados) {
            for (size_t i = 0; i < paso.resultados.size(); ++i)
                partes.push_back({{"functionResponse", {{"name", nombre_api(paso.llamadas[i].nombre)}, {"response", {{"result", paso.resultados[i]}}}}}});
            if (!paso.detras.empty()) partes.push_back({{"text", paso.detras}});
            resultados = false;
        } else partes.push_back({{"text", x.texto}});
        for (size_t i = 0; i < x.imagenes.size(); ++i) partes.push_back({{"inline_data", {{"mime_type", x.tipo(i)}, {"data", x.imagenes[i]}}}});
        cont.push_back({{"role", x.rol == "assistant" ? "model" : "user"}, {"parts", partes}});
    }
    j["contents"] = cont;
    if (q.herramientas) {
        json f = json::array();
        for (const auto & h : q.herramientas->hs) f.push_back({{"name", nombre_api(h.nombre)}, {"description", h.descripcion}, {"parametersJsonSchema", json::parse(h.parametros.dump())}});
        j["tools"] = json::array({{{"functionDeclarations", f}}});
    }
    if (!q.sistema.empty()) j["systemInstruction"] = {{"parts", json::array({{{"text", q.sistema}}})}};
    json g = json::object();
    g["maxOutputTokens"] = std::max(1024, q.tope / std::max(1, q.ret.dividir_tope));
    if (q.enviar_temp && !q.ret.sin_temp) g["temperature"] = q.temp;
    const double v = gemini_version(q.modelo);
    const bool piensa = q.pensar && !q.ret.cierre;
    if (!q.ret.sin_nivel_google && v >= 2.5) {
        json t = {{"includeThoughts", piensa}};
        if (v >= 3.0) {
            static const char * n[] = {"low", "medium", "high", "high", "high"};
            t["thinkingLevel"] = piensa ? n[std::clamp(q.escala - q.ret.bajar, 0, 4)] : "low";
        } else {   // 2.5: presupuesto en tokens (flash admite 0; pro, de 128 a 32768)
            const bool pro = contiene(minus(q.modelo), "pro");
            const int minimo = pro ? 128 : 0, maximo = pro ? 32768 : 24576;
            t["thinkingBudget"] = !piensa ? minimo : q.presupuesto < 0 ? -1 : std::clamp(q.presupuesto, std::max(minimo, 128), maximo);
        }
        g["thinkingConfig"] = t;
    }
    j["generationConfig"] = g;
    return j;
}

// ------------------------------------------------------------------ curl
// Carpeta temporal privada: se borra sola.
class CarpetaTemporal {
  public:
    CarpetaTemporal() {
        static int contador = 0;
        std::error_code ec;
        for (int i = 0; i < 50; ++i) {
            const auto t = std::chrono::steady_clock::now().time_since_epoch().count();
            dir_ = fs::temp_directory_path(ec) / ("cece-nube-" + std::to_string(t) + "-" + std::to_string(++contador));
            if (fs::create_directory(dir_, ec)) {
                fs::permissions(dir_, fs::perms::owner_all, fs::perm_options::replace, ec);
                ok_ = true;
                return;
            }
        }
    }
    ~CarpetaTemporal() {
        std::error_code ec;
        if (ok_) fs::remove_all(dir_, ec);
    }
    bool ok() const { return ok_; }
    const fs::path & dir() const { return dir_; }

  private:
    fs::path dir_;
    bool ok_ = false;
};

// Texto entre comillas para un archivo de configuración de curl.
inline std::string comillas_curl(const std::string & s) {
    std::string r = "\"";
    for (char c : s) {
        if (c == '\\' || c == '"') { r += '\\'; r += c; }
        else if (c == '\n') r += "\\n";
        else if (c == '\r') r += "\\r";
        else if (c == '\t') r += "\\t";
        else r += c;
    }
    return r + "\"";
}

// Una línea de la salida de curl (sin el salto de línea).  false = fin.
inline bool leer_linea_tubo(FILE * f, std::string & s) {
    s.clear();
    char b[8192];
    while (std::fgets(b, sizeof b, f)) {
        s += b;
        if (!s.empty() && s.back() == '\n') {
            s.pop_back();
            if (!s.empty() && s.back() == '\r') s.pop_back();
            return true;
        }
    }
    return !s.empty();
}

struct Salida {
    int http = 0;
    bool red = false;                       // la conexión se cortó (o no se pudo abrir)
    std::string texto, razon, error, fin;
    int tok_in = -1, tok_out = -1, tok_razon = -1;
    bool cortada_por_presupuesto = false;   // se abandonó el razonamiento al llegar al presupuesto
    bool parada = false;                    // Ctrl+C
    bool hubo_datos = false;
    std::vector<std::pair<std::string, std::string>> llamadas;  // 🧰 las que llegan aparte: nombre y argumentos (a trozos)
    int propuestos = 0, aceptados = 0;        // tokens del borrador (DFlash, MTP, diccionario) y los que acertó
    double espera = 0;                        // ⏳ los segundos que pide esperar (retry-after o el texto del error)
    int tok_cache = 0;  // (de los de entrada, los que ya tenía leídos)
    double lee_tok_s = 0, escribe_tok_s = 0;  // ⚡ las que mide el servidor local (ik_llama.cpp: «timings»)
};

// ⏳ «… on tokens per minute (TPM): Limit 8000, Used 7100, Requested 2300. Please try again in 10.5s» (Groq y OpenAI).
inline long numero_tras(const std::string & m, const std::string & palabra) {
    for (size_t i = m.find(palabra); i != std::string::npos; i = m.find(palabra, i + 1)) {
        size_t j = i + palabra.size();
        while (j < m.size() && (m[j] == ' ' || m[j] == ':')) ++j;
        if (j < m.size() && std::isdigit((unsigned char) m[j])) return std::atol(m.c_str() + j);
    }
    return -1;
}
// Una petición que no cabe en el límite por minuto ni esperando.
inline bool no_cabe_en_el_minuto(const std::string & error, long & limite, long & pedido) {
    const std::string m = minus(error);
    limite = numero_tras(m, "limit");
    pedido = numero_tras(m, "requested");
    return contiene(m, "tokens per minute") && limite > 0 && pedido > limite;
}
// Segundos que pide esperar («7m12.5s», «10.5s», «340ms»); 0 si no lo dice.
inline double segundos_que_pide(const std::string & error) {
    const std::string m = minus(error);
    size_t i = m.find("try again in ");
    if (i == std::string::npos) return 0;
    i += 13;
    double total = 0;
    while (i < m.size() && std::isdigit((unsigned char) m[i])) {
        char * fin = nullptr;
        const double v = std::strtod(m.c_str() + i, &fin);
        i = (size_t) (fin - m.c_str());
        if (m.compare(i, 2, "ms") == 0) { total += v / 1000; break; }
        if (i < m.size() && m[i] == 'h') total += v * 3600;
        else if (i < m.size() && m[i] == 'm') total += v * 60;
        else { total += v; break; }
        ++i;
    }
    return total;
}

inline int est_tokens(size_t bytes) { return (int) ((double) bytes / 3.5) + 1; }

// Mensaje de error de lo que devolvió la API (en cualquiera de sus formas).
inline std::string mensaje_de_error(const std::string & cuerpo) {
    try {
        const json j = json::parse(cuerpo);
        const json * e = j.is_object() && j.contains("error") ? &j["error"] : (j.is_array() && !j.empty() && j[0].contains("error") ? &j[0]["error"] : nullptr);
        if (e) {
            if (e->is_string()) return e->get<std::string>();
            std::string m = e->value("message", "");
            const std::string par = e->contains("param") && (*e)["param"].is_string() ? (*e)["param"].get<std::string>() : "";
            if (!par.empty()) m += " (" + par + ")";
            if (!m.empty()) return m;
        }
        if (j.is_object() && j.contains("message") && j["message"].is_string()) return j["message"].get<std::string>();
    } catch (...) {}
    return recortar(cuerpo).substr(0, 400);
}

// Una petición con curl, leyendo la respuesta según llega.  La clave va en un archivo de configuración dentro de una
// carpeta temporal privada (nunca en la orden: se vería en la lista de procesos), que se borra al cerrar.
struct TuboCurl {
    FILE * f = nullptr;
    std::unique_ptr<CarpetaTemporal> tmp;
};
inline std::vector<TuboCurl> & tubos_curl() {
    static thread_local std::vector<TuboCurl> t;  // (cada hilo, las suyas: el servidor hace varias peticiones a la vez)
    return t;
}
// Las cabeceras de la última respuesta (en minúsculas).
inline std::map<std::string, std::string> cabeceras_curl(FILE * f) {
    std::map<std::string, std::string> r;
    std::string t;
    for (const auto & x : tubos_curl())
        if (x.f == f) leer_archivo(x.tmp->dir() / "cabeceras.txt", t);
    for (const auto & l : partir(t, '\n')) {
        if (empieza(l, "HTTP/")) { r.clear(); continue; }  // (una redirección, o el proxy: cuenta la última)
        const size_t k = l.find(':');
        if (k != std::string::npos) r[minus(recortar(l.substr(0, k)))] = recortar(l.substr(k + 1));
    }
    return r;
}
inline FILE * abrir_curl(const std::string & metodo, const std::string & url, const std::vector<std::string> & cabeceras,
                         const std::string * cuerpo, std::string & err, bool una_punto_uno = false) {
    auto tmp = std::make_unique<CarpetaTemporal>();
    if (!tmp->ok()) { err = "couldn't create a temporary folder"; return nullptr; }
    if (cuerpo && !escribir_archivo(tmp->dir() / "cuerpo.json", *cuerpo)) { err = "couldn't write the request"; return nullptr; }
    std::string cfg = "url = " + comillas_curl(url) + "\nrequest = " + comillas_curl(metodo) + "\n";
    for (const auto & h : cabeceras) cfg += "header = " + comillas_curl(h) + "\n";
    if (cuerpo) cfg += "data-binary = \"@cuerpo.json\"\n";
    // (sin esperar un «100 Continue» para mandar algo grande, y con señales de vida: un router que olvida la conexión la corta)
    if (cuerpo) cfg += "header = \"Expect:\"\n";
    if (una_punto_uno) cfg += "http1.1\n";
    cfg += "dump-header = \"cabeceras.txt\"\nkeepalive-time = 20\ntcp-nodelay\n";
    cfg += "silent\nshow-error\nno-buffer\nconnect-timeout = 20\nspeed-time = 900\nspeed-limit = 1\n"
           "write-out = \"\\n[[HTTP %{http_code}]]\\n\"\n";
    if (!escribir_archivo(tmp->dir() / "curl.cfg", cfg)) { err = "couldn't prepare the request"; return nullptr; }
    std::error_code ec;
    fs::permissions(tmp->dir() / "curl.cfg", fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
    const std::string dir = ruta_txt(tmp->dir());
#ifdef _WIN32
    const std::string orden = "cd /d \"" + dir + "\" && curl -K curl.cfg 2>&1";
#else
    std::string dq;
    for (char c : dir) dq += c == '\'' ? std::string("'\\''") : std::string(1, c);
    const std::string orden = "cd '" + dq + "' && curl -K curl.cfg 2>&1";
#endif
    FILE * f = abrir_proceso(orden, "r");
    if (!f) { err = "couldn't run curl (is it installed?)"; return nullptr; }
    tubos_curl().push_back({f, std::move(tmp)});
    return f;
}
// Cierra (si curl sigue recibiendo, se para al escribir en el tubo cerrado) y borra la carpeta temporal.
inline int cerrar_curl(FILE * f) {
    const int rc = cerrar_proceso(f);
    auto & t = tubos_curl();
    for (size_t i = 0; i < t.size(); ++i)
        if (t[i].f == f) { t.erase(t.begin() + (long) i); break; }
    return rc;
}

// Una línea escrita sin que se vea en la pantalla (para pegar claves).  Si no es una terminal, se lee normal.
inline bool leer_linea_oculta(std::string & out) {
#if defined(_WIN32)
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD modo = 0;
    const bool consola = in != INVALID_HANDLE_VALUE && GetConsoleMode(in, &modo);
    if (consola) SetConsoleMode(in, modo & ~(DWORD) ENABLE_ECHO_INPUT);
    const bool ok = leer_linea(out);
    if (consola) SetConsoleMode(in, modo);
#else
    termios antes{};
    const bool tty = isatty(0) && tcgetattr(0, &antes) == 0;
    if (tty) {
        termios sin_eco = antes;
        sin_eco.c_lflag &= ~(tcflag_t) ECHO;
        tcsetattr(0, TCSANOW, &sin_eco);
    }
    const bool ok = leer_linea(out);
    if (tty) tcsetattr(0, TCSANOW, &antes);
#endif
    std::printf("\n");
    return ok;
}

// ------------------------------------------------------------------ el motor
class MotorRemoto {
  public:
    Muestreo muestreo;

    // 🖼 ¿Ve imágenes?
    bool ve_imagenes() const {
        if (!d_.prov) return false;
        if (es_motor_local(d_.prov->id)) return ve_local_;
        if (es_nube_auto(d_.prov)) return !candidatos_ia(1000, true).empty();
        return modelo_ve(*d_.prov, d_.modelo);
    }

    void configurar(const Destino & d, const std::string & clave, const std::string & url_base, uint32_t contexto) {
        d_ = d;
        clave_ = clave;
        url_ = url_base;
        if (url_.empty()) {
            const std::string v = d.prov->var_url && *d.prov->var_url ? recortar(entorno(d.prov->var_url)) : "";
            url_ = v.empty() ? d.prov->url : v;
        }
        while (url_.size() > 1 && url_.back() == '/') url_.pop_back();
        ctx_ = contexto > 0 ? contexto : (uint32_t) d.prov->contexto;
        if (contexto == 0 && !es_motor_local(d.prov->id) && !es_nube_auto(d.prov))
            if (const int c = dato_de(*d.prov, d.modelo).ctx; c > 0) ctx_ = (uint32_t) std::clamp(c, 2048, 10000000);
    }
    const Destino & destino() const { return d_; }
    // ☁️ Los tokens que deja por petición el plan de la empresa, si se sabe (0: no hay límite conocido).
    long limite_peticion() const { return !d_.prov || es_motor_local(d_.prov->id) || es_nube_auto(d_.prov) ? 0 : UsoIA::una().cuenta(d_.id()).lim.tpm; }

    uint32_t contexto() const { return ctx_; }
    int tokens_de(const std::string & t) const { return (int) (t.size() + 3) / 4; }  // aproximado (como Hermes: 4 letras)
    std::string descripcion() const {
        if (es_nube_auto(d_.prov)) return "Cloud Auto · the best of your AIs that has room each time";
        return std::string(d_.prov->nombre) + " · " + d_.modelo + " · " + url_;
    }
    const std::string & url() const { return url_; }
    void rehacer_muestreo() { enviar_temp_ = true; }   // solo se manda la temperatura si la pides (--temp, /temp)
    std::string huella_estado() const { return "remoto"; }
    bool guardar_estado(const fs::path &) { return false; }   // no hay contexto que guardar: la API lo recibe entero cada vez
    size_t cargar_estado(const fs::path &) { return 0; }
    bool guardar_estado_ram(std::vector<uint8_t> &, size_t) { return false; }
    size_t cargar_estado_ram(const std::vector<uint8_t> &) { return 0; }

    // ☁️ Contesta el modelo elegido y, si no puede (está lleno, no le cabe, falla o no hay conexión), otra de tus IA.  Lo que ya se
    // está leyendo no se repite: solo se pasa a otra si aún no había escrito nada.
    Respuesta responder(const std::vector<Mensaje> & mensajes, const std::string & sistema, const NivelPensar & nivel, int max_tokens,
                        int & olvidados) {
        if (es_motor_local(d_.prov->id)) return responder_uno(mensajes, sistema, nivel, max_tokens, olvidados);
        // 🔒 Por aquí pasa todo lo que va a una empresa: lo que se habló con un modelo de este equipo se queda.
        if (std::any_of(mensajes.begin(), mensajes.end(), [](const Mensaje & m) { return m.local; })) {
            std::vector<Mensaje> van;
            bool recien = false;  // (el primero después de lo de aquí: se dice)
            for (const auto & m : mensajes) {
                if (m.local) { recien = true; continue; }
                if (m.rol == "assistant") recien = false;
                van.push_back(m);
            }
            while (!van.empty() && van.front().rol != "user") van.erase(van.begin());
            Respuesta r;
            if (van.empty()) { r.error = "this was talked about with a model of this computer, so it isn't sent to " + std::string(d_.prov->nombre) + ": write it again, or go on with a model of this computer"; return r; }
            if (recien) {
                const std::string t = std::string("🔒 What you talked about with the model of this computer stays here: ") + d_.prov->nombre + " starts from this message";
                std::printf("%s   %s%s\n", TENUE, t.c_str(), RESET);
                if (g_aviso_api) (*g_aviso_api)(t);
            }
            int olv = 0;
            return responder(van, sistema, nivel, max_tokens, olv);
        }
        const bool nube = es_nube_auto(d_.prov);
        const bool relevo = nube || (con_relevo_ && ajustes_nube().relevo);
        bool imagenes = false;
        long tokens = est_tokens(sistema.size() + (g_herramientas_nube ? g_herramientas_nube->letras : 0)) + 1024;
        for (size_t i = (size_t) std::max(0, olvidados); i < mensajes.size(); ++i) {
            imagenes = imagenes || !mensajes[i].imagenes.empty();
            tokens += est_tokens(mensajes[i].texto.size()) + 4 + 1600 * (long) mensajes[i].imagenes.size();
        }
        const auto avisar = [](const std::string & t) {
            std::printf("%s   ☁ %s%s\n", TENUE, t.c_str(), RESET);
            std::fflush(stdout);
            if (g_aviso_api) (*g_aviso_api)("☁ " + t);
        };
        Respuesta r;
        std::string primero;  // el error del que elegiste (es el que se cuenta si no puede ninguna)
        std::vector<std::string> hechos;
        if (!nube) {
            const int antes = olvidados;
            puede_otra_ = relevo && !candidatos_ia(tokens, imagenes, d_.id()).empty();
            r = responder_uno(mensajes, sistema, nivel, max_tokens, olvidados);
            if (r.error.empty() || r.parada || !relevo || !r.texto.empty() || !r.razonamiento.empty() || que_fallo(http_, r.error) == FalloIA::Peticion) return r;
            if (r.no_cupo > 0 && g_puede_encoger) return r;  // (mejor el modelo que elegiste, con las instrucciones más cortas)
            olvidados = antes;
            primero = r.error;
            hechos.push_back(d_.id());
        }
        const long no_cupo = r.no_cupo;
        const auto quitar = [&](std::vector<CandidatoIA> v) {
            std::vector<CandidatoIA> x;
            for (auto & c : v) if (std::find(hechos.begin(), hechos.end(), c.d.id()) == hechos.end()) x.push_back(c);
            return x;
        };
        auto lista = quitar(candidatos_ia(tokens, imagenes));
        if (lista.empty() && nube) {
            // Ninguna la acepta entera: se prueba con la que más deja, que encoge lo que se manda.
            lista = quitar(candidatos_ia(2500, imagenes));
            if (lista.empty() && imagenes) lista = quitar(candidatos_ia(2500, false));
            std::sort(lista.begin(), lista.end(), [](const CandidatoIA & a, const CandidatoIA & b) {
                const auto deja = [](const CandidatoIA & c) { const long l = UsoIA::una().cuenta(c.d.id()).lim.tpm; return l > 0 ? l : 1000000000L; };
                return deja(a) > deja(b);
            });
            if (lista.empty()) {
                r.error = empresa_lista(*d_.prov) ? "none of your AIs can answer right now: in «API keys» you can see what each one is waiting for (and tick more of them)"
                                                  : "Cloud Auto needs an API key: add one in «API keys» (Groq, Google, Cerebras, Mistral and OpenRouter have free ones)";
                return r;
            }
        }
        for (size_t k = 0; k < lista.size() && k < 8; ++k) {
            const CandidatoIA & c = lista[k];
            if (hay_que_parar()) { r.parada = true; return r; }
            if (c.espera > 3) {  // (todas llenas: a la que menos falte)
                avisar(std::string("your AIs are full for now: ") + c.d.prov->nombre + " has room in " + std::to_string((int) std::ceil(c.espera)) + " s");
                if (!esperar(c.espera)) { r.parada = true; return r; }
            }
            MotorRemoto otro;
            otro.con_relevo_ = false;
            otro.puede_otra_ = k + 1 < lista.size();
            otro.muestreo = muestreo;
            otro.enviar_temp_ = enviar_temp_;
            otro.configurar(c.d, clave_de(*c.d.prov), "", 0);
            if (!nube) avisar(std::string(d_.prov->nombre) + " can't answer now (" + en_corto(primero) + "): " + c.d.prov->nombre + " · " + c.d.modelo + " answers");
            const int antes = olvidados;
            Respuesta x = otro.responder_uno(mensajes, sistema, nivel, max_tokens, olvidados);
            hechos.push_back(c.d.id());
            http_ = otro.http_;
            if (x.error.empty() || x.parada || !x.texto.empty() || !x.razonamiento.empty()) {
                x.quien = c.d.id();
                if (nube && x.error.empty() && !x.parada && !g_callado) std::printf("%s   ☁ answered by %s · %s%s\n", TENUE, c.d.prov->nombre, c.d.modelo.c_str(), RESET);
                return x;
            }
            olvidados = antes;
            if (x.no_cupo > 0 && g_puede_encoger && nube) return x;
            if (primero.empty()) primero = x.error;
            r = x;
        }
        if (r.no_cupo == 0) r.no_cupo = no_cupo;
        if (!primero.empty()) r.error = primero + (hechos.size() > 1 ? " · and none of your other AIs could answer either (" + std::to_string(hechos.size() - 1) + " tried)" : "");
        return r;
    }

    // Una pregunta a este modelo y a ningún otro.
    Respuesta responder_uno(const std::vector<Mensaje> & mensajes_in, const std::string & sistema_in, const NivelPensar & nivel_in, int max_tokens,
                            int & olvidados) {
        NivelPensar nivel = nivel_in;
        if (nivel.automatico)  // (con un plan de pocos tokens por minuto, lo que piensa también cuenta)
            if (const long tpm = limite_peticion(); tpm > 0 && tpm <= 12000) nivel.nombre = "bajo";
        std::vector<Mensaje> encogidos;
        const std::vector<Mensaje> * de = &mensajes_in;
        Respuesta r;
        if (d_.modelo.empty() && !elegir_si_falta(r.error)) return r;
        Peticion q;
        q.modelo = d_.modelo;
        // 🧰 Las herramientas, aparte; Claude las entiende igual de bien en el texto (y así no hay que devolverle sus pensamientos firmados).
        const HerramientasNube * const hn = es_motor_local(d_.prov->id) ? nullptr : g_herramientas_nube;
        if (hn && !hn->hs.empty() && d_.prov->forma != FormaApi::Anthropic && !SinHerramientas::uno().es(d_.id())) q.herramientas = hn;
        const std::string sistema = hn && !q.herramientas && !hn->en_texto.empty() ? sistema_in + (sistema_in.empty() ? "" : "\n\n") + hn->en_texto : sistema_in;
        const size_t letras_sistema = sistema.size() + (q.herramientas ? hn->letras : 0);
        q.sistema = sistema;
        // (un recado de una charla en xmax lleva las mismas instrucciones: así no hay que leerla otra vez)
        const bool como_xmax = nivel.xmax() || (g_ya_leido && g_ya_leido->nivel == "xmax" && d_.prov && std::string(d_.prov->id) == "fast");
        if (como_xmax) q.sistema = sistema.empty() ? NivelPensar::kInstruccionXmax : sistema + "\n\n" + NivelPensar::kInstruccionXmax;
        q.escala = escala_nivel(nivel);
        q.pensar = nivel.activo();
        q.presupuesto = nivel.activo() ? nivel.presupuesto() : 0;
        if (nivel.automatico && d_.prov->forma != FormaApi::Anthropic) q.presupuesto = -1;  // (sin cortarle: habría que preguntarle otra vez)
        q.enviar_temp = enviar_temp_;
        const Muestreo e = muestreo_efectivo(muestreo, nivel.activo());
        q.temp = e.temp;
        q.top_p = e.top_p;
        q.top_k = e.top_k;
        q.min_p = e.min_p;
        q.presencia = e.presencia;
        q.sin_cache = sin_cache_;
        q.esfuerzos = esfuerzos_;
        const int reserva = nivel.personalizado() ? nivel.respuesta_personalizada() : 4096;
        const int maximo = d_.prov->max_salida;
        const bool aqui = es_motor_local(d_.prov->id);  // (en este equipo no cuesta dinero: el tope es el contexto)
        if (max_tokens > 0) { q.tope = max_tokens; q.tope_del_usuario = true; }
        else if (!nivel.activo()) q.tope = std::min(maximo, 16000);
        else if (q.presupuesto >= 0) q.tope = std::min(maximo, q.presupuesto + reserva);
        else q.tope = maximo;
        q.tope = std::min(q.tope, maximo);

        // Lo que se manda: el historial desde `olvidados`; si no cabe en la entrada que toca, se olvidan los más antiguos.
        // (en este equipo, como mucho medio contexto para la respuesta: con uno pequeño, el historial también tiene que caber)
        int limite_entrada = nivel.personalizado() ? nivel.entrada
                                                         : std::max(std::min(2048, (int) ctx_ / 2), (int) ctx_ - (aqui ? std::min(q.tope, (int) ctx_ / 2) : q.tope) - (aqui ? (int) ctx_ / 16 : 1024));
        // ⏱ El plan de la empresa deja tantos tokens por minuto, y la respuesta también cuenta: lo que se manda se hace a esa medida.
        const CuentaIA cuenta = aqui ? CuentaIA{} : UsoIA::una().cuenta(d_.id());
        const long por_minuto = cuenta.lim.tpm;
        const double factor = cuenta.factor > 0 ? std::max(1.0, cuenta.factor) : 1.1;
        if (por_minuto > 0) limite_entrada = std::min(limite_entrada, std::max(512, (int) ((por_minuto - std::min(por_minuto / 4, 2048L) - 128) / factor)));
        olvidados = std::clamp(olvidados, 0, std::max(0, (int) mensajes_in.size() - 1));
        auto coste_de = [&](const std::vector<Mensaje> & v, size_t desde) {
            int t = est_tokens(letras_sistema);
            for (size_t i = desde; i < v.size(); ++i) t += est_tokens(v[i].texto.size()) + 4 + 1600 * (int) v[i].imagenes.size();
            return t;
        };
        if (por_minuto > 0 && est_tokens(letras_sistema) > limite_entrada * 3 / 4) {  // (ni sin conversación: quien llama manda menos instrucciones)
            r.no_cupo = por_minuto;
            r.error = que_no_cabe(por_minuto);
            http_ = 413;
            return r;
        }
        // Con un límite así, antes de olvidar mensajes enteros se recortan por el centro los largos (archivos, resultados), los viejos primero.
        if (por_minuto > 0 && coste_de(mensajes_in, (size_t) olvidados) > limite_entrada) {
            encogidos = mensajes_in;
            for (int vuelta = 0; vuelta < 2; ++vuelta)
                for (size_t i = (size_t) olvidados; i < encogidos.size() && coste_de(encogidos, (size_t) olvidados) > limite_entrada; ++i) {
                    const bool ultimo = i + 1 == encogidos.size();
                    if (ultimo != (vuelta == 1)) continue;
                    const size_t sobra = (size_t) std::max(0, coste_de(encogidos, (size_t) olvidados) - limite_entrada) * 7 / 2, hay = encogidos[i].texto.size();
                    const size_t minimo = ultimo ? 3000 : 700;
                    if (hay > minimo + 200) encogidos[i].texto = sin_centro(encogidos[i].texto, std::max(minimo, hay > sobra ? hay - sobra : 0));
                    if (!ultimo && encogidos[i].imagenes.size() > 0) { encogidos[i].imagenes.clear(); encogidos[i].texto += "\n[an earlier image, left out]"; }
                }
            de = &encogidos;
        }
        const std::vector<Mensaje> & mensajes = *de;
        auto coste = [&](size_t desde) {
            int t = est_tokens(letras_sistema);
            for (size_t i = desde; i < mensajes.size(); ++i) t += est_tokens(mensajes[i].texto.size()) + 4 + 1600 * (int) mensajes[i].imagenes.size();
            return t;
        };
        while ((size_t) olvidados + 1 < mensajes.size() && coste((size_t) olvidados) > limite_entrada) ++olvidados;
        while ((size_t) olvidados + 1 < mensajes.size() && mensajes[(size_t) olvidados].rol != "user") ++olvidados;
        for (size_t i = (size_t) olvidados; i < mensajes.size(); ++i) {
            if (mensajes[i].texto.empty()) continue;
            const std::string rol = mensajes[i].rol == "assistant" ? "assistant" : "user";
            if (!q.mensajes.empty() && q.mensajes.back().rol == rol) q.mensajes.back().texto += "\n\n" + mensajes[i].texto;  // sin turnos repetidos
            else q.mensajes.push_back({rol, mensajes[i].texto, rol == "assistant" ? mensajes[i].razonamiento : std::string(), {}, {}});
            if (rol == "user" && ve_imagenes())
                for (const auto & f : mensajes[i].imagenes) {
                    std::string datos;
                    if (!adjuntos::leer_imagen(f, datos) || adjuntos::mime(datos).empty()) continue;
                    if (!aqui) aligerar(datos, 700000, 1568);
                    else if (lado_imagen_ > 0) aligerar(datos, 0, lado_imagen_);
                    q.mensajes.back().imagenes.push_back(equipo::base64(std::vector<uint8_t>(datos.begin(), datos.end())));
                    q.mensajes.back().tipos.push_back(adjuntos::mime(datos));
                }
        }
        if (d_.prov && std::string(d_.prov->id) == "groq") {  // (admite tres imágenes por petición: las últimas)
            size_t quedan = 3;
            for (auto x = q.mensajes.rbegin(); x != q.mensajes.rend(); ++x) {
                const size_t sobran = x->imagenes.size() > quedan ? x->imagenes.size() - quedan : 0;
                x->imagenes.erase(x->imagenes.begin(), x->imagenes.begin() + (std::ptrdiff_t) sobran);
                x->tipos.erase(x->tipos.begin(), x->tipos.begin() + (std::ptrdiff_t) std::min(sobran, x->tipos.size()));
                if (sobran > 0) x->texto += "\n[" + std::to_string(sobran) + " earlier images left out: this provider takes three at a time]";
                quedan -= x->imagenes.size();
            }
        }
        r.olvidados = olvidados;
        if (q.mensajes.empty()) { r.error = "there's nothing to send"; return r; }
        // ✂️ La respuesta no se corta por un número: en este equipo puede ocupar todo lo que queda del contexto y, por API, el
        // máximo del modelo.  (Los tokens del prompt son una estimación; si se queda sin sitio, continuar.hpp la sigue.)
        const auto lo_que_queda = [&](int tope) {
            if (max_tokens > 0 || nivel.personalizado()) return tope;
            return aqui ? std::max(tope, (int) ctx_ - coste((size_t) olvidados)) : std::max(tope, std::min(maximo, 32000));
        };
        q.tope = lo_que_queda(q.tope);

        g_parar = false;
        g_generando = true;
        const auto t0 = std::chrono::steady_clock::now();
        bool en_razon = false;
        GuardaVigia vigia;
        auto emitir = [&](const std::string & s, bool razon) {
            vigiar(s, razon);
            if (g_callado || al_destino(s, razon)) return;
            if (razon) {
                if (!en_razon) { std::printf("%s💭 ", TENUE); en_razon = true; }
                std::printf("%s%s", TENUE, s.c_str());
            } else {
                if (en_razon) { std::printf("%s\n\n", RESET); en_razon = false; }
                std::printf("%s", s.c_str());
            }
            std::fflush(stdout);
        };
        const auto t_api = std::chrono::steady_clock::now();
        Salida s = pedir(q, nivel, emitir);
        http_ = s.http;
        if (!aqui) {
            const std::string id = d_.id();
            const double seg = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_api).count();
            bool fotos = false;  // (con imágenes, la cuenta no dice nada de las letras por token)
            for (const auto & x : q.mensajes) fotos = fotos || !x.imagenes.empty();
            if (s.error.empty() && !s.parada) UsoIA::una().bien(id, s.tok_in > 0 ? s.tok_in : (long) coste((size_t) olvidados), fotos ? 0 : coste((size_t) olvidados), s.tok_out > 0 ? s.tok_out : est_tokens(s.texto.size() + s.razon.size()), seg);
            else if (!s.parada) UsoIA::una().mal(id, que_fallo(s.http, s.error), s.error, s.espera);
        }
        // ✂️ No le cabe a su plan, y ahora ya se sabe cuánto deja: otra vez, a la medida.
        if (long limite = 0, pedido = 0; !aqui && !s.parada && s.texto.empty() && s.razon.empty() && por_minuto == 0 && no_cabe_en_el_minuto(s.error, limite, pedido) &&
            UsoIA::una().cuenta(d_.id()).lim.tpm > 0) {
            if (g_aviso_api) (*g_aviso_api)("✂️ " + std::string(d_.prov->nombre) + " takes " + std::to_string(limite) + " tokens per minute in your plan: sending less of this conversation");
            g_generando = false;
            return responder_uno(mensajes_in, sistema_in, nivel_in, max_tokens, olvidados);
        }
        int tok_in = s.tok_in, tok_out = s.tok_out, tok_razon = s.tok_razon;
        std::string texto = s.texto, razon = s.razon;

        // Cierre: el razonamiento llegó a su presupuesto (o se comió el tope sin llegar a responder): el modelo responde ya.
        // Si el tope lo puso el usuario (--max, max_tokens), se respeta: el cierre solo gasta lo que quede.
        const bool truncada = s.fin == "length" || s.fin == "max_tokens" || s.fin == "MAX_TOKENS";
        if (s.error.empty() && !s.parada && (s.cortada_por_presupuesto || (texto.empty() && ((truncada && !q.tope_del_usuario) || (s.red && !razon.empty()))))) {
            if (en_razon) { std::printf("%s", RESET); en_razon = false; }
            std::printf("\n%s   ✂ reasoning closed (%s): answering with what was thought%s\n\n", TENUE,
                        s.cortada_por_presupuesto ? ("level " + nivel.en_ingles() + ", " + std::to_string(nivel.presupuesto()) + " tokens").c_str()
                                                  : s.red ? "the connection was cut" : "the token limit ran out", RESET);
            Peticion c = q;
            c.ret = Retoques{};
            c.ret.cierre = true;
            c.tope = lo_que_queda(std::min(maximo, std::max(1024, reserva)));
            if (q.tope_del_usuario) c.tope = std::clamp(q.tope - (tok_out > 0 ? tok_out : est_tokens(razon.size())), 1, c.tope);
            std::string nota = "[System note] Your private reasoning was cut when it reached the thinking limit. ";
            if (!razon.empty()) {
                const std::string cola = razon.size() > 24000 ? razon.substr(razon.size() - 24000) : razon;
                nota += "This is what you had thought so far:\n<reasoning>\n" + cola + "\n</reasoning>\n";
            }
            nota += "Finish now: answer the user with the best you have, without reasoning further.";
            c.sistema = q.sistema.empty() ? nota : q.sistema + "\n\n" + nota;
            Salida s2 = pedir(c, nivel, emitir, /*cierre=*/true);
            texto += s2.texto;
            if (!s2.error.empty()) s.error = s2.error;
            http_ = s2.http;
            if (s.tok_in >= 0 && s2.tok_in >= 0) tok_in += s2.tok_in;
            if (s.tok_out >= 0 && s2.tok_out >= 0) tok_out += s2.tok_out;
            s.parada = s2.parada;
            r.razon_recortada = s.cortada_por_presupuesto;
            r.cortada = s2.fin == "length" || s2.fin == "max_tokens" || s2.fin == "MAX_TOKENS";
        } else if (s.error.empty() && !s.parada && (truncada || (s.red && !texto.empty()))) {
            r.cortada = true;  // (también si se cortó la conexión a mitad: continuar.hpp sigue por donde iba)
        }
        if (r.cortada && !s.red && (q.tope_del_usuario || nivel.personalizado())) {  // (el límite lo pusiste tú)
            r.cortada = false;
            if (!aqui) s.error = fmt("the answer reached the limit of %d tokens (raise --max or the level)", q.tope);
        }
        if (en_razon) std::printf("%s", RESET);
        g_generando = false;

        r.segundos = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        r.texto = recortar(texto);
        r.razonamiento = recortar(razon);
        r.parada = s.parada;
        r.error = s.error;
        r.leidos = tok_in > 0 ? tok_in : 0;
        if (aqui && s.tok_cache > 0) {  // (lo que ya tenía leído)
            r.reutilizados = std::min(s.tok_cache, r.leidos);
            r.leidos -= r.reutilizados;
        }
        r.tokens = tok_out >= 0 ? tok_out : est_tokens(texto.size() + razon.size());
        r.tokens_razon = tok_razon >= 0 ? tok_razon : est_tokens(razon.size());
        r.tok_s = r.segundos > 0 ? r.tokens / r.segundos : 0;
        if (s.escribe_tok_s > 0) r.tok_s = s.escribe_tok_s;  // ⚡ el servidor local mide la escritura sola
        if (s.lee_tok_s > 0) r.lectura_tok_s = s.lee_tok_s;
        r.propuestos = s.propuestos;
        r.aceptados = s.aceptados;
        if (d_.prov && es_motor_local(d_.prov->id)) {
            // (en tu equipo: el chat ya dice la velocidad)
        } else if (s.error.empty() && !s.parada && (tok_in >= 0 || tok_out >= 0) && !g_callado)
            std::printf("\n%s   ☁ %s · %s%s%s%s%s\n", TENUE, d_.modelo.c_str(), tok_in >= 0 ? (std::to_string(tok_in) + " input tokens").c_str() : "",
                        tok_in >= 0 && tok_out >= 0 ? " · " : "", tok_out >= 0 ? (std::to_string(tok_out) + " output").c_str() : "",
                        tok_razon > 0 ? (" (" + std::to_string(tok_razon) + " razonando)").c_str() : "", RESET);
        tras_vigia(vigia.v, r);
        return r;
    }

    // Los modelos que ve la clave (GET /models).  También sirve para comprobar que la clave vale (no gasta nada).
    bool listar_modelos(std::vector<std::string> & ids, std::string & err, DatosModelos * datos = nullptr) {
        ids.clear();
        const std::string url = url_ + (d_.prov->forma == FormaApi::Google ? "/models?pageSize=1000"
                                        : d_.prov->forma == FormaApi::Anthropic ? "/models?limit=1000" : "/models");
        std::string linea, cuerpo;
        int http = 0;
        for (int vez = 0; vez < 3 && http == 0; ++vez) {  // (si se corta la conexión, otra vez)
            if (vez > 0) std::this_thread::sleep_for(std::chrono::milliseconds(500 * vez));
            FILE * f = abrir_curl("GET", url, cabeceras(false), nullptr, err, vez > 0);
            if (!f) return false;
            cuerpo.clear();
            while (leer_linea_tubo(f, linea)) {
                if (linea.rfind("[[HTTP ", 0) == 0) http = std::atoi(linea.c_str() + 7);
                else cuerpo += linea + "\n";
            }
            cerrar_curl(f);
        }
        if (http != 200) {
            err = http == 0 ? "couldn't connect to " + std::string(d_.prov->nombre) + (cuerpo.empty() ? "" : ": " + recortar(cuerpo).substr(0, 300))
                            : std::string(d_.prov->nombre) + " answered " + std::to_string(http) + ": " + mensaje_de_error(cuerpo);
            if (http == 401 || http == 403) err += " · the key isn't valid";
            return false;
        }
        try {
            const json j = json::parse(cuerpo);
            const json & todos = j.is_array() ? j : j.contains("models") ? j["models"] : j.contains("data") ? j["data"] : j;
            if (todos.is_array())
                for (const json & x : todos) {
                    if (!x.is_object()) continue;
                    if (x.contains("active") && x["active"] == false) continue;  // (Groq: retirado)
                    if (x.contains("supportedGenerationMethods") && x["supportedGenerationMethods"].is_array()) {  // (Google: solo los que escriben)
                        const json & g = x["supportedGenerationMethods"];
                        if (std::find(g.begin(), g.end(), "generateContent") == g.end()) continue;
                    }
                    std::string id = x.contains("id") && x["id"].is_string() ? x["id"].get<std::string>()
                                     : x.contains("name") && x["name"].is_string() ? x["name"].get<std::string>() : "";
                    if (empieza(id, "models/")) id = id.substr(7);
                    if (id.empty()) continue;
                    ids.push_back(id);
                    if (!datos) continue;
                    // Cada una lo llama a su manera; lo que no diga, se queda sin saber.
                    DatoModelo d;
                    for (const char * k : {"context_length", "context_window", "max_context_length", "inputTokenLimit", "max_model_len", "max_input_tokens"})
                        if (d.ctx == 0 && x.contains(k) && x[k].is_number() && x[k].get<double>() >= 1024) d.ctx = (int) std::min(x[k].get<double>(), 1e7);
                    const json * en = x.contains("architecture") && x["architecture"].is_object() && x["architecture"].contains("input_modalities") ? &x["architecture"]["input_modalities"]
                                      : x.contains("input_modalities") ? &x["input_modalities"] : nullptr;
                    if (en && en->is_array()) d.ve = std::any_of(en->begin(), en->end(), [](const json & m) { return m == "image"; }) ? 1 : 0;
                    if (x.contains("capabilities") && x["capabilities"].is_object() && x["capabilities"].contains("vision") && x["capabilities"]["vision"].is_boolean())
                        d.ve = x["capabilities"]["vision"].get<bool>() ? 1 : 0;
                    (*datos)[id] = d;
                }
        } catch (...) {
            err = "an answer I don't understand";
            return false;
        }
        std::sort(ids.begin(), ids.end());
        return true;
    }

    Respuesta medir(int, int, bool) {
        Respuesta r;
        r.error = "bench makes no sense with a remote provider: the speed is its server's";
        return r;
    }

  protected:
    bool sin_cache_ = false;  // (bench)
    std::vector<std::string> esfuerzos_;  // los niveles de razonamiento que admite la plantilla (motores locales)
    int lado_imagen_ = 0;      // 👁 si las imágenes las mira la CPU: de más píxeles que esto no se mandan (0: tal cual)
    bool con_relevo_ = true;   // si no puede, que conteste otra
    bool puede_otra_ = false;  // hay otra que puede contestar ya: mejor pasar a ella que esperar
    bool ve_local_ = false;  // ⚡ servidor local de ik_llama.cpp: ve imágenes si se arrancó con su mmproj

  private:
    Destino d_;
    std::string clave_, url_;
    uint32_t ctx_ = 0;
    bool enviar_temp_ = false;
    int http_ = 0;  // lo que contestó la última petición

    std::string que_no_cabe(long limite) const {
        return std::string(d_.prov->nombre) + " takes " + std::to_string(limite) + " tokens per minute in your plan, and the instructions and tools of this session need more: add another key in «API keys», "
               "use «Only chat» or choose another model";
    }
    // Un error, para una nota de una línea.
    static std::string en_corto(const std::string & e) {
        const std::string m = minus(e);
        if (contiene(m, "tokens per minute") || contiene(m, "per-minute") || contiene(m, "rate limit")) return "its per-minute limit";
        if (contiene(m, "per day") || contiene(m, "daily")) return "its daily limit";
        if (contiene(m, "credit") || contiene(m, "quota") || contiene(m, "balance")) return "no credit";
        if (contiene(m, "key")) return "its key isn't valid";
        if (contiene(m, "connect") || contiene(m, "curl")) return "no connection with it";
        std::string c = e.substr(0, e.find('\n'));
        return cortar(c, 90);
    }
    // Espera (contándolo en el panel).  false: lo paraste.
    static bool esperar(double seg) {
        if (g_espera_api) *g_espera_api = (int64_t) std::time(nullptr) + (int64_t) std::ceil(seg);
        const auto hasta = std::chrono::steady_clock::now() + std::chrono::milliseconds((int64_t) (seg * 1000) + 300);
        while (std::chrono::steady_clock::now() < hasta && !hay_que_parar()) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (g_espera_api) *g_espera_api = 0;
        return !hay_que_parar();
    }
    // 🖼 Una foto o una captura grande se manda más pequeña (1568 píxeles de lado, en JPEG): la IA ve lo mismo y no se corta el envío.
    static void aligerar(std::string & datos, size_t desde, int lado) {
        if (datos.size() < desde) return;
        equipo::Imagen im;
        if (!equipo::leer_imagen(std::vector<uint8_t>(datos.begin(), datos.end()), im)) return;
        const bool grande = std::max(im.ancho, im.alto) > lado;
        if (desde == 0 && !grande) return;
        const auto j = equipo::jpeg(equipo::reducir(im, lado), desde == 0 ? 92 : 85);
        if (!j.empty() && (desde == 0 || j.size() < datos.size())) datos.assign(j.begin(), j.end());
    }

    std::string direccion(const Peticion &) const {
        switch (d_.prov->forma) {
            case FormaApi::OpenAI: return url_ + "/chat/completions";
            case FormaApi::Anthropic: return url_ + "/messages";
            case FormaApi::Google: {
                std::string m = d_.modelo;
                if (empieza(m, "models/")) m = m.substr(7);
                return url_ + "/models/" + m + ":streamGenerateContent?alt=sse";
            }
        }
        return url_;
    }
    std::vector<std::string> cabeceras(bool continuo = true) const {
        std::vector<std::string> h = {"Content-Type: application/json", continuo ? "Accept: text/event-stream" : "Accept: application/json"};
        switch (d_.prov->forma) {
            case FormaApi::OpenAI: if (!clave_.empty()) h.push_back("Authorization: Bearer " + clave_); break;
            case FormaApi::Anthropic: h.push_back("x-api-key: " + clave_); h.push_back("anthropic-version: 2023-06-01"); break;
            case FormaApi::Google: h.push_back("x-goog-api-key: " + clave_); break;
        }
        return h;
    }

    // Una empresa sin modelo puesto y sin lista aún: se mira la lista y se coge el mejor.
    bool elegir_si_falta(std::string & err) {
        std::vector<std::string> ids;
        DatosModelos datos;
        if (!listar_modelos(ids, err, &datos)) return false;
        guardar_modelos(*d_.prov, ids, datos);
        d_.modelo = modelo_de(*d_.prov);
        if (d_.modelo.empty()) { err = std::string(d_.prov->nombre) + " doesn't list any chat model for this key: write its name in «API keys»"; return false; }
        if (const int c = dato_de(*d_.prov, d_.modelo).ctx; c > 0) ctx_ = (uint32_t) std::clamp(c, 2048, 10000000);
        return true;
    }

    // Una petición, con los reintentos por parámetros que la API no admita.
    template <class F> Salida pedir(Peticion q, const NivelPensar & nivel, F && emitir, bool cierre = false) {
        Salida s;
        int esperas = 0, cortes = 0;
        const bool aqui = es_motor_local(d_.prov->id);
        const bool prueba = std::getenv("CECE_PRUEBA_SIN_ESPERA") != nullptr;
        for (int intento = 0; intento < 6; ++intento) {
            s = Salida{};
            json cuerpo;
            switch (d_.prov->forma) {
                case FormaApi::OpenAI: cuerpo = cuerpo_openai(*d_.prov, q); break;
                case FormaApi::Anthropic: cuerpo = cuerpo_anthropic(*d_.prov, q); break;
                case FormaApi::Google: cuerpo = cuerpo_google(*d_.prov, q); break;
            }
            const std::string datos = cuerpo.dump(-1, ' ', false, json::error_handler_t::replace);
            enviar(q, datos, nivel, emitir, s, cierre, cortes > 0);
            // 🧰 La llamada a una herramienta salió mal en la empresa (gpt-oss, a veces): otra vez; y si no, contadas en el texto.
            if (!aqui && !s.parada && !s.error.empty() && fallo_de_herramienta(s.error)) {
                if (const std::string que = sin_herramienta(q, s.error); !que.empty()) {
                    std::printf("%s   ↻ %s%s\n", TENUE, que.c_str(), RESET);
                    continue;
                }
            }
            if (s.http == 200 || s.hubo_datos || s.parada) return s;
            // 🔁 Se cortó la conexión sin contestar nada (el Wi-Fi, el router, su servidor): otra vez, de nuevas.
            if (s.red && !aqui && cortes < (puede_otra_ ? 2 : 5)) {
                static const double pausa[] = {0.4, 1.5, 4, 8, 15};
                std::printf("%s   🔁 The connection with %s was cut: trying again…%s\n", TENUE, d_.prov->nombre, RESET);
                std::fflush(stdout);
                if (!prueba && !esperar(pausa[cortes])) { s = Salida{}; s.parada = true; return s; }
                ++cortes;
                --intento;
                continue;
            }
            if (s.http >= 500 && !aqui && cortes < (puede_otra_ ? 0 : 2)) {  // (su servidor falla un momento)
                if (!prueba && !esperar(cortes ? 4 : 1.5)) { s = Salida{}; s.parada = true; return s; }
                ++cortes;
                --intento;
                continue;
            }
            // ⏳ Límite por minuto: si dice cuánto falta y es poco, se espera y se repite (si no hay otra que pueda ya).
            if (const double seg = s.http == 429 ? s.espera : 0; seg > 0 && seg <= (puede_otra_ ? 4 : 65) && esperas < 4) {
                ++esperas;
                --intento;
                std::printf("%s   ⏳ %s: per-minute limit reached, waiting %.0f s%s\n", TENUE, d_.prov->nombre, std::ceil(seg), RESET);
                std::fflush(stdout);
                if (!esperar(prueba ? 0.05 : seg)) { s = Salida{}; s.parada = true; return s; }
                continue;
            }
            // La API rechazó la petición: si se puede arreglar quitando o bajando algo, se reintenta.
            const std::string que = retocar(s.error, q);
            if (que.empty()) break;
            std::printf("%s   ↻ %s%s\n", TENUE, que.c_str(), RESET);
        }
        return s;
    }

    static bool fallo_de_herramienta(const std::string & error) {
        const std::string m = minus(error);
        return contiene_alguno(m, {"tool_use_failed", "failed to call a function", "tool call validation failed", "tool choice is none", "but model called a tool", "failed to parse tool call"});
    }
    // Lo que se cambia para que salga ("": nada más que probar).
    std::string sin_herramienta(Peticion & q, const std::string & error) const {
        const std::string nombre = d_.prov->nombre;
        const bool mal_hecha = fallo_de_herramienta(error);
        if (mal_hecha && q.ret.otra_llamada < 2) { ++q.ret.otra_llamada; return nombre + ": the tool call came out wrong: trying again"; }
        if (!q.herramientas) return "";
        if (!mal_hecha) SinHerramientas::uno().apuntar(d_.id());
        if (!q.herramientas->en_texto.empty()) q.sistema += (q.sistema.empty() ? "" : "\n\n") + q.herramientas->en_texto;
        q.herramientas = nullptr;
        q.ret.otra_llamada = 0;
        return nombre + " doesn't take tools with this model: describing them in the instructions";
    }

    // ¿Qué parámetro rechazó la API?  Lo baja o lo quita; devuelve lo que hizo ("" si no sabe).
    std::string retocar(const std::string & msg_in, Peticion & q) const {
        const std::string m = minus(msg_in);
        Retoques & r = q.ret;
        const std::string nombre = d_.prov->nombre;
        if (long limite = 0, pedido = 0; no_cabe_en_el_minuto(m, limite, pedido)) {
            // Lo que cuenta es lo que se manda más lo que se pide escribir: se pide menos, si con eso cabe.
            size_t letras = q.sistema.size();
            for (const auto & x : q.mensajes) letras += x.texto.size();
            const long mandado = r.tope_minuto > 0 ? r.tope_minuto : q.tope < 32000 ? q.tope : 0;
            const long entrada = mandado > 0 && pedido > mandado ? pedido - mandado : est_tokens(letras) * 5L / 4;
            const long sitio = limite - entrada - 64;
            if (sitio < 512 || (r.tope_minuto > 0 && sitio >= r.tope_minuto)) return "";
            r.tope_minuto = (int) sitio;
            return nombre + " allows " + std::to_string(limite) + " tokens per minute: asking for at most " + std::to_string(sitio);
        }
        // (el texto del error que habla de herramientas, funciones o su esquema: este modelo no las admite así)
        if (q.herramientas && contiene_alguno(m, {"tool", "function", "signature", "parametersjsonschema", "invalid schema"}))
            if (const std::string que = sin_herramienta(q, msg_in); !que.empty()) return que;
        if (contiene(m, "reasoning_format") && !r.sin_formato) { r.sin_formato = true; return nombre + " doesn't support reasoning_format with this model: removing it"; }
        if (contiene(m, "stream_options") && !r.sin_stream_opts) {
            r.sin_stream_opts = true;
            return nombre + " doesn't support stream_options: removing it";
        }
        if (contiene_alguno(m, {"effort", "reasoning"}) && !r.sin_esfuerzo && !contiene(m, "thinking.type")) {
            if (contiene(m, "thinking") && contiene(m, "adaptive") && r.forzar_modo != 2 && d_.prov->forma == FormaApi::Anthropic) {
                // sigue abajo
            } else {
                const std::string antes = esfuerzo_para(*d_.prov, q, q.modelo);
                ++r.bajar;
                const std::string ahora = esfuerzo_para(*d_.prov, q, q.modelo);
                if (ahora.empty()) { r.sin_esfuerzo = true; return nombre + " doesn't support the effort «" + antes + "» with this model: removing it"; }
                return nombre + " doesn't support the effort «" + antes + "» with this model: trying «" + ahora + "»";
            }
        }
        if (contiene(m, "thinking") || contiene(m, "budget_tokens") || contiene(m, "adaptive")) {
            if (d_.prov->forma == FormaApi::Anthropic) {
                const bool manual = r.forzar_modo == 1 || (r.forzar_modo == 0 && anthropic_manual(q.modelo));
                if (manual && contiene(m, "adaptive") && r.forzar_modo != 2) { r.forzar_modo = 2; return "this model wants adaptive thinking: switching"; }
                if (!manual && contiene_alguno(m, {"budget_tokens", "enabled"}) && r.forzar_modo != 1) { r.forzar_modo = 1; return "this model wants thinking with a budget: switching"; }
            }
            if (!r.sin_thinking) { r.sin_thinking = true; return nombre + " doesn't support the thinking parameter with this model: removing it"; }
        }
        if (contiene_alguno(m, {"thinkingconfig", "thinking_level", "thinkinglevel", "thinkingbudget", "thinking_budget"}) && !r.sin_nivel_google) {
            r.sin_nivel_google = true;
            return "this Google model doesn't support thinkingConfig: removing it";
        }
        if (contiene(m, "max_completion_tokens") && !r.tope_nuevo && es_generica(*d_.prov)) { r.tope_nuevo = true; return nombre + " calls the token limit max_completion_tokens: changing it"; }
        if (contiene_alguno(m, {"max_tokens", "max_completion_tokens"}) && contiene_alguno(m, {"unsupported", "not supported", "unknown", "unrecognized", "extra", "unexpected"}) && !r.sin_tope && es_generica(*d_.prov)) {
            r.sin_tope = true;
            return nombre + " doesn't take a token limit with this model: removing it";
        }
        if (contiene(m, "temperature") && !r.sin_temp) { r.sin_temp = true; return "this model doesn't support temperature: removing it"; }
        if (contiene_alguno(m, {"max_tokens", "max_completion_tokens", "maxoutputtokens", "output tokens", "max output"}) && q.tope / r.dividir_tope > 4096) {
            r.dividir_tope *= 2;
            return "the token limit is too high for this model: lowering it to " + std::to_string(q.tope / r.dividir_tope);
        }
        return "";
    }

    template <class F> void enviar(const Peticion & q, const std::string & datos, const NivelPensar & nivel, F & emitir, Salida & s, bool cierre, bool una_punto_uno = false) {
        std::string err;
        FILE * f = abrir_curl("POST", direccion(q), cabeceras(), &datos, err, una_punto_uno);
        if (!f) { s.error = err; return; }
        std::string linea, ajeno;
        int razon_est = 0;
        const bool vigilar = !cierre && q.pensar && q.presupuesto >= 0 && !nivel.xmax();
        const int limite_razon = q.presupuesto + q.presupuesto / 10 + 64;
        auto emitir_razon = [&](const std::string & t) {
            if (t.empty()) return;
            s.razon += t;
            emitir(t, true);
            razon_est += est_tokens(t.size());
        };
        auto emitir_texto = [&](const std::string & t) {
            if (t.empty()) return;
            s.texto += t;
            emitir(t, false);
        };
        bool abortar = false;
        while (leer_linea_tubo(f, linea)) {
            if (hay_que_parar()) { s.parada = true; break; }
            if (linea.rfind("[[HTTP ", 0) == 0) { s.http = std::atoi(linea.c_str() + 7); continue; }
            if (linea.rfind("data:", 0) != 0) {
                if (!linea.empty() && linea[0] != ':' && linea.rfind("event:", 0) != 0 && linea.rfind("id:", 0) != 0 && linea.rfind("retry:", 0) != 0)
                    ajeno += linea + "\n";
                continue;
            }
            std::string carga = linea.substr(5);
            if (!carga.empty() && carga[0] == ' ') carga.erase(0, 1);
            if (carga == "[DONE]") continue;
            json j;
            try { j = json::parse(carga); } catch (...) { continue; }
            if (!s.hubo_datos && !(j.is_object() && j.contains("error"))) s.hubo_datos = true;
            try {
                procesar(j, s, emitir_razon, emitir_texto);
            } catch (...) {}
            if (!s.error.empty() && s.hubo_datos && j.contains("error")) break;
            if (vigilar && s.texto.empty() && razon_est > limite_razon) { abortar = true; break; }
        }
        const bool interrumpido = s.parada || abortar;
        const bool aqui = es_motor_local(d_.prov->id);
        if (!interrumpido && s.error.empty())  // 🧰 las llamadas que llegaron aparte, como si las hubiera escrito
            for (const auto & [nombre, args] : s.llamadas) if (!nombre.empty()) emitir_texto((s.texto.empty() ? "" : "\n") + llamada_a_texto(nombre, args, q.herramientas));
        if (!aqui && !interrumpido) {
            const auto h = cabeceras_curl(f);
            UsoIA::una().cabeceras(d_.id(), h);
            if (const auto it = h.find("retry-after"); it != h.end()) s.espera = segundos_de_reinicio(it->second);
        }
        const int rc = cerrar_curl(f);
        if (abortar) {
            s.cortada_por_presupuesto = true;
            s.fin = "";
        }
        if (interrumpido) return;
        // (curl dice por qué se cortó: «curl: (55) Send failure…»; si ya había contestado, es que se cortó a mitad)
        s.red = !aqui && (s.http == 0 || (s.http == 200 && s.fin.empty() && (contiene(ajeno, "curl: (") || (rc != 0 && !s.hubo_datos))));
        if (s.red && s.http == 200 && s.texto.empty() && s.razon.empty()) { s.http = 0; s.hubo_datos = false; }  // (no llegó nada: como si no)
        if (s.http != 200 && s.error.empty()) {
            const std::string cuerpo = ajeno.empty() ? "" : ajeno;
            std::string msg = mensaje_de_error(cuerpo);
            if (s.http == 0 && cuerpo.empty()) msg = "couldn't connect to " + std::string(d_.prov->nombre) + " (is there internet and is curl installed?)";
            else if (s.http == 0 && !aqui)
                msg = "the connection with " + std::string(d_.prov->nombre) + " keeps being cut (" + recortar(cuerpo).substr(0, 160) + "): check your internet connection";
            else if (s.http == 0) msg = recortar(cuerpo).substr(0, 300);
            if (s.http == 401 || s.http == 403) msg += " · check the key: cece-local-ai-run keys set " + std::string(d_.prov->id);
            else if (long limite = 0, pedido = 0; no_cabe_en_el_minuto(msg, limite, pedido))
                msg += " · this conversation is too big for your plan (" + std::to_string(limite) + " tokens per minute)";
            else if (s.http == 429 && !contiene_alguno(minus(msg), {"limit", "quota", "credit", "balance"})) msg += " · usage limit or no credit in your account";
            s.error = (s.http ? std::string(d_.prov->nombre) + " answered " + std::to_string(s.http) + ": " : std::string()) + msg;
        }
        if (s.http == 429)
            if (const double t = segundos_que_pide(s.error); t > 0) s.espera = t;
        if (s.http == 200 && s.error.empty() && s.texto.empty() && (s.fin == "MALFORMED_FUNCTION_CALL" || s.fin == "UNEXPECTED_TOOL_CALL"))
            s.error = std::string(d_.prov->nombre) + ": tool_use_failed (" + minus(s.fin) + ")";
        if (s.http == 200 && s.texto.empty() && s.razon.empty() && s.error.empty() && s.tok_out <= 0 && s.fin.empty() && !s.hubo_datos)
            s.error = std::string(d_.prov->nombre) + " returned nothing";
    }

    // Un trozo de la respuesta en continuo, según la API.
    template <class R, class T> void procesar(const json & j, Salida & s, R & razon, T & texto) const {
        auto cadena = [](const json & x, const char * k) { return x.contains(k) && x[k].is_string() ? x[k].get<std::string>() : std::string(); };
        if (j.is_object() && j.contains("error") && !j.contains("choices") && !j.contains("candidates")) {
            s.error = std::string(d_.prov->nombre) + ": " + mensaje_de_error(j.dump());
            return;
        }
        if (d_.prov->forma == FormaApi::OpenAI) {
            if (j.contains("choices") && j["choices"].is_array() && !j["choices"].empty()) {
                const json & c = j["choices"][0];
                if (c.contains("delta") && c["delta"].is_object()) {
                    const json & dl = c["delta"];
                    razon(cadena(dl, "reasoning_content"));
                    razon(cadena(dl, "reasoning"));
                    texto(cadena(dl, "content"));
                    if (dl.contains("tool_calls") && dl["tool_calls"].is_array())
                        for (const json & t : dl["tool_calls"]) {
                            if (!t.is_object() || !t.contains("function") || !t["function"].is_object()) continue;
                            const json & fn = t["function"];
                            const std::string nombre = cadena(fn, "name");
                            // (cada trozo dice de cuál es; si no lo dice, con nombre es otra y sin él, la última)
                            size_t n = t.contains("index") && t["index"].is_number_integer() ? (size_t) std::max(0, t["index"].get<int>()) : nombre.empty() && !s.llamadas.empty() ? s.llamadas.size() - 1 : s.llamadas.size();
                            if (n > 200) continue;
                            if (s.llamadas.size() <= n) s.llamadas.resize(n + 1);
                            if (s.llamadas[n].first.empty()) s.llamadas[n].first = nombre;
                            if (fn.contains("arguments")) s.llamadas[n].second += fn["arguments"].is_string() ? fn["arguments"].get<std::string>() : fn["arguments"].is_null() ? "" : fn["arguments"].dump();
                        }
                }
                if (c.contains("finish_reason") && c["finish_reason"].is_string()) s.fin = c["finish_reason"].get<std::string>();
                if (c.contains("usage") && c["usage"].is_object()) usar_openai(c["usage"], s);   // Kimi lo da dentro de la opción
            }
            if (j.contains("usage") && j["usage"].is_object()) usar_openai(j["usage"], s);
            else if (j.contains("x_groq") && j["x_groq"].is_object() && j["x_groq"].contains("usage") && j["x_groq"]["usage"].is_object()) usar_openai(j["x_groq"]["usage"], s);
            if (j.contains("timings") && j["timings"].is_object()) {  // (llama-server / ik_llama.cpp)
                const json & t = j["timings"];
                if (t.contains("prompt_per_second") && t["prompt_per_second"].is_number()) s.lee_tok_s = t["prompt_per_second"].get<double>();
                if (t.contains("predicted_per_second") && t["predicted_per_second"].is_number()) s.escribe_tok_s = t["predicted_per_second"].get<double>();
                if (t.contains("draft_n") && t["draft_n"].is_number_integer()) s.propuestos = t["draft_n"].get<int>();
                if (t.contains("draft_n_accepted") && t["draft_n_accepted"].is_number_integer()) s.aceptados = t["draft_n_accepted"].get<int>();
            }
        } else if (d_.prov->forma == FormaApi::Anthropic) {
            const std::string t = cadena(j, "type");
            if (t == "content_block_delta" && j.contains("delta")) {
                const json & dl = j["delta"];
                const std::string dt = cadena(dl, "type");
                if (dt == "thinking_delta") razon(cadena(dl, "thinking"));
                else if (dt == "text_delta") texto(cadena(dl, "text"));
            } else if (t == "message_start" && j.contains("message") && j["message"].contains("usage")) {
                const json & u = j["message"]["usage"];
                if (u.contains("input_tokens") && u["input_tokens"].is_number()) s.tok_in = u["input_tokens"].get<int>();
                for (const char * k : {"cache_read_input_tokens", "cache_creation_input_tokens"})
                    if (u.contains(k) && u[k].is_number() && s.tok_in >= 0) s.tok_in += u[k].get<int>();
            } else if (t == "message_delta") {
                if (j.contains("delta") && j["delta"].contains("stop_reason") && j["delta"]["stop_reason"].is_string()) s.fin = j["delta"]["stop_reason"].get<std::string>();
                if (j.contains("usage") && j["usage"].contains("output_tokens") && j["usage"]["output_tokens"].is_number()) s.tok_out = j["usage"]["output_tokens"].get<int>();
            } else if (t == "error") {
                s.error = std::string(d_.prov->nombre) + ": " + mensaje_de_error(j.dump());
            }
        } else {  // Google
            if (j.contains("candidates") && j["candidates"].is_array() && !j["candidates"].empty()) {
                const json & c = j["candidates"][0];
                if (c.contains("content") && c["content"].contains("parts") && c["content"]["parts"].is_array())
                    for (const json & p : c["content"]["parts"]) {
                        const std::string t = cadena(p, "text");
                        if (p.contains("functionCall") && p["functionCall"].is_object()) {
                            const json & fn = p["functionCall"];
                            const std::string nombre = cadena(fn, "name"), args = fn.contains("args") ? fn["args"].dump() : "{}";
                            if (const std::string firma = cadena(p, "thoughtSignature"); !firma.empty()) FirmasGoogle::uno().poner(FirmasGoogle::huella(nombre, jsonv::parse(args, nullptr, false)), firma);
                            s.llamadas.push_back({nombre, args});
                            continue;
                        }
                        if (p.contains("thought") && p["thought"].is_boolean() && p["thought"].get<bool>()) razon(t);
                        else texto(t);
                    }
                if (c.contains("finishReason") && c["finishReason"].is_string()) s.fin = c["finishReason"].get<std::string>();
            }
            if (j.contains("usageMetadata") && j["usageMetadata"].is_object()) {
                const json & u = j["usageMetadata"];
                if (u.contains("promptTokenCount") && u["promptTokenCount"].is_number()) s.tok_in = u["promptTokenCount"].get<int>();
                const int c = u.contains("candidatesTokenCount") && u["candidatesTokenCount"].is_number() ? u["candidatesTokenCount"].get<int>() : 0;
                const int th = u.contains("thoughtsTokenCount") && u["thoughtsTokenCount"].is_number() ? u["thoughtsTokenCount"].get<int>() : 0;
                if (c + th > 0) s.tok_out = c + th;
                if (th > 0) s.tok_razon = th;
            }
        }
    }
    static void usar_openai(const json & u, Salida & s) {
        if (u.contains("prompt_tokens") && u["prompt_tokens"].is_number()) s.tok_in = u["prompt_tokens"].get<int>();
        if (u.contains("prompt_tokens_details") && u["prompt_tokens_details"].is_object())
            if (const json & d = u["prompt_tokens_details"]; d.contains("cached_tokens") && d["cached_tokens"].is_number()) s.tok_cache = d["cached_tokens"].get<int>();
        if (u.contains("completion_tokens") && u["completion_tokens"].is_number()) s.tok_out = u["completion_tokens"].get<int>();
        if (u.contains("completion_tokens_details") && u["completion_tokens_details"].is_object()) {
            const json & d = u["completion_tokens_details"];
            if (d.contains("reasoning_tokens") && d["reasoning_tokens"].is_number()) s.tok_razon = d["reasoning_tokens"].get<int>();
        }
    }
};

}  // namespace cece
