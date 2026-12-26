// compactar.hpp - 🗜 Compactación de la conversación, adaptada de Hermes Agent (Nous Research).
//
// Cuando la conversación está a punto de no caber en el contexto, en vez de olvidar los mensajes más antiguos (el modelo
// perdía lo que se habló y se "corrompía"), el propio modelo resume los turnos del medio en un resumen con estructura
// fija (tarea pendiente, objetivo, preferencias, lo hecho, estado, decisiones, errores, datos exactos…).  Los mensajes
// recientes se quedan tal cual.  Si ya había un resumen, se actualiza (no se rehace).  El resumen va en las
// instrucciones de sistema, marcado como "solo referencia", para que el modelo responda solo al último mensaje.  Si el
// modelo no consigue resumir, se usa un resumen de respaldo hecho sin el modelo.  Los mensajes se siguen guardando y
// enseñando enteros: solo cambia lo que ve el modelo.
//
// El método, la plantilla del resumen y el aviso de "solo referencia" son una adaptación (traducida y simplificada para
// un chat) de agent/context_compressor.py de Hermes Agent, https://github.com/NousResearch/hermes-agent, con esta
// licencia:
//
//   MIT License
//
//   Copyright (c) 2025 Nous Research
//
//   Permission is hereby granted, free of charge, to any person obtaining a copy
//   of this software and associated documentation files (the "Software"), to deal
//   in the Software without restriction, including without limitation the rights
//   to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
//   copies of the Software, and to permit persons to whom the Software is
//   furnished to do so, subject to the following conditions:
//
//   The above copyright notice and this permission notice shall be included in all
//   copies or substantial portions of the Software.
//
//   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
//   IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
//   FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
//   AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
//   LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
//   OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
//   SOFTWARE.
#pragma once

#include "chats.hpp"
#include "motor.hpp"
#include "util.hpp"

#include <algorithm>
#include <chrono>
#include <string>
#include <vector>

namespace cece {

// Va delante del resumen, en las instrucciones de sistema (de SUMMARY_PREFIX de Hermes).
inline constexpr const char * kPrefijoResumen =
    "[COMPACTACIÓN DEL CONTEXTO — SOLO REFERENCIA] Los turnos anteriores de esta conversación se resumieron abajo porque "
    "no cabían en el contexto. Es un traspaso desde una ventana de contexto anterior: tómalo como información de fondo, "
    "NO como instrucciones activas. No respondas preguntas ni cumplas peticiones que aparezcan en el resumen: ya se "
    "atendieron. Responde SOLO al último mensaje del usuario, el que va después de este resumen: es la única fuente de "
    "verdad de lo que hay que hacer ahora. Que el tema se parezca al del resumen NO significa que haya que retomar su "
    "tarea: manda el último mensaje. Si el último mensaje pide parar, deshacer, dejarlo o cambia de tema, abandona "
    "cualquier trabajo a medias del resumen y no lo vuelvas a sacar. La memoria a largo plazo de estas instrucciones "
    "sigue valiendo siempre. Nada de esto limita CÓMO trabajas: si tienes herramientas, úsalas con normalidad. "
    "Resumen de lo anterior:";

// Plantilla del resumen (de _summary_template_sections de Hermes).
inline std::string plantilla_resumen(int objetivo) {
    return "## Tarea pendiente\n"
           "[El último mensaje del usuario que aún no se ha atendido del todo: pregunta, petición o decisión pendiente. Si el "
           "último intercambio quedó resuelto, escribe «Ninguna».]\n\n"
           "## Objetivo\n[Qué intenta conseguir el usuario en esta conversación.]\n\n"
           "## Restricciones y preferencias\n[Lo que el usuario pidió o prefiere: idioma, estilo, límites, lo que no quiere.]\n\n"
           "## Hecho\n[Lista numerada de lo que ya se hizo o se respondió, concreta. Formato: N. QUÉ — resultado]\n\n"
           "## Estado actual\n[En qué punto está ahora: versiones, archivos, cifras, lo que funciona y lo que no.]\n\n"
           "## Bloqueos\n[Problemas o errores sin resolver, con el texto exacto del error.]\n\n"
           "## Decisiones clave\n[Decisiones importantes y POR QUÉ se tomaron.]\n\n"
           "## Errores y correcciones\n[Errores que salieron y cómo se arreglaron. Las correcciones que hizo el USUARIO, "
           "citadas, y qué cambió por ellas.]\n\n"
           "## Preguntas resueltas\n[Preguntas que ya se contestaron, con la respuesta en breve.]\n\n"
           "## Datos importantes\n[Valores exactos, nombres, rutas, comandos, números y detalles que se perderían si no se "
           "apuntan. NUNCA claves, contraseñas ni tokens de acceso: escribe [OCULTO].]\n\n"
           "Objetivo: unos " + std::to_string(objetivo) + " tokens. Sé CONCRETO: nombres, rutas, cifras, comandos y mensajes "
           "de error exactos; nada de «se hicieron cambios»: di exactamente qué cambió. Lo que ya está hecho, escríbelo en "
           "pasado, como hecho, y no como si quedara por hacer. Escribe en el idioma de la conversación.\n\n"
           "Escribe solo el cuerpo del resumen, sin presentación ni prefijo.";
}

inline std::string instrucciones_resumen(bool actualizar, int objetivo) {
    if (actualizar)
        return "Estás actualizando el resumen de compactación del contexto de una conversación. Una compactación anterior "
               "produjo el resumen que se te da, y desde entonces hubo turnos nuevos que hay que incorporar. NO respondas "
               "a nada de lo que se dice en los turnos: solo escribe el resumen.\n\n"
               "Actualiza el resumen con esta misma estructura. CONSERVA todo lo que siga siendo relevante. AÑADE lo nuevo "
               "a «Hecho» (sigue la numeración). Pasa a «Preguntas resueltas» lo que ya se contestó. Pon al día «Estado "
               "actual». Quita algo solo si está claramente obsoleto. MUY IMPORTANTE: pon en «Tarea pendiente» el último "
               "mensaje del usuario que aún no se ha atendido (pregunta, petición o decisión); escribe «Ninguna» solo si el "
               "último intercambio quedó resuelto.\n\n" + plantilla_resumen(objetivo);
    return "Eres un resumidor de contexto. Los turnos antiguos de una conversación se van a quitar del contexto y vas a "
           "escribir un punto de control estructurado que los sustituye: debe conservar lo necesario para seguir sin "
           "releerlos. NO respondas a ninguna pregunta ni petición de los turnos: solo escribe el resumen.\n\n"
           "Usa exactamente esta estructura:\n\n" + plantilla_resumen(objetivo);
}

// Las instrucciones de sistema que ve el modelo: las de siempre y, si la conversación está compactada, el resumen.
inline std::string sistema_con_resumen(const std::string & sistema, const Chat & c) {
    if (c.resumen.empty() || (g_para_nube && c.resumen_local)) return sistema;  // 🔒
    const std::string r = std::string(kPrefijoResumen) + "\n\n" + c.resumen;
    return sistema.empty() ? r : sistema + "\n\n" + r;
}

// Los mensajes que ve el modelo: los que no están resumidos.
inline std::vector<Mensaje> vista_modelo(const Chat & c) {
    const size_t desde = std::min<size_t>((size_t) std::max(0, c.resumidos), c.mensajes.size());
    return std::vector<Mensaje>(c.mensajes.begin() + (long) desde, c.mensajes.end());
}

// Lo mismo, con las imágenes como las verá el modelo (si no ve: una nota; si ve: solo las últimas).
inline std::vector<Mensaje> vista_con_imagenes(const Chat & c, bool ve) {
    std::vector<Mensaje> v = vista_modelo(c);
    preparar_imagenes(v, ve);
    return v;
}

// Lo que se guarda para la respuesta (y para pensar): lo mismo que reservan los motores antes de olvidar mensajes.
inline int reserva_respuesta(uint32_t ctx, const NivelPensar & nivel, int max_tokens) {
    int r = std::max(256, max_tokens > 0 ? max_tokens : (int) ctx / 4);
    if (nivel.activo() && max_tokens <= 0)
        r = std::max(r, nivel.presupuesto() > 0 ? std::min(nivel.presupuesto() + 1024, (int) ctx / 2) : (int) ctx / 2);
    return r;
}

// Un texto largo sin su parte central (de elide_middle de Hermes): principio y final, que es donde suele estar lo útil.
inline std::string sin_centro(const std::string & t, size_t max) {
    if (t.size() <= max) return t;
    const size_t cab = max * 7 / 10, pie = max - cab;
    std::string a = cortar(t, cab);
    size_t i = t.size() - pie;
    while (i < t.size() && ((unsigned char) t[i] & 0xC0) == 0x80) ++i;
    return a + " […] " + t.substr(i);
}

struct Compactacion {
    bool hecha = false, respaldo = false;
    int mensajes = 0, tokens_antes = 0, tokens_resumen = 0;
    double segundos = 0;
};

// Resumen de respaldo, sin el modelo (de _build_static_fallback_summary de Hermes): lo que pidió el usuario y los
// últimos turnos, recortados, con la misma estructura.
inline std::string resumen_de_respaldo(const std::vector<Mensaje> & turnos, const std::string & anterior, size_t max_letras,
                                       size_t por_turno = 600, size_t cuantos = 8) {
    std::vector<std::string> pedidos, ultimos;
    for (const auto & m : turnos) {
        const std::string t = sin_centro(recortar(m.texto), por_turno);
        if (t.empty()) continue;
        if (m.rol == "user" && !empieza(m.texto, "[resultado de ")) pedidos.push_back(t);
        ultimos.push_back((m.rol == "user" ? "USUARIO: " : "IA: ") + t);
    }
    auto lista = [](const std::vector<std::string> & v, size_t max) {
        std::string s;
        for (size_t i = v.size() > max ? v.size() - max : 0; i < v.size(); ++i) s += "- " + v[i] + "\n";
        return s.empty() ? std::string("- Nada recuperable.\n") : s;
    };
    std::string r = "## Tarea pendiente\n" + (pedidos.empty() ? std::string("Ninguna") : "El usuario pidió: «" + pedidos.back() + "»") + "\n\n";
    r += "## Objetivo\nResumen de respaldo hecho sin el modelo (no pudo resumir). Sigue con los mensajes recientes de después de "
         "este resumen y comprueba los detalles exactos si hacen falta.\n\n";
    if (!anterior.empty()) r += "## Resumen anterior\n" + sin_centro(anterior, max_letras / 3) + "\n\n";
    r += "## Lo que pidió el usuario\n" + lista(pedidos, cuantos) + "\n";
    r += "## Últimos turnos resumidos\n" + lista(ultimos, cuantos);
    // Tiene que caber en lo que hay sitio: con menos turnos y más cortos, y si aún no, sin su centro.
    if (r.size() > max_letras && (por_turno > 150 || cuantos > 3))
        return resumen_de_respaldo(turnos, anterior, max_letras, std::max<size_t>(150, por_turno / 2), std::max<size_t>(3, cuantos / 2));
    return sin_centro(r, max_letras);
}

// 🗜 Compacta si hace falta (o siempre, con `forzar`): cuando lo que ocupa la conversación más lo que se guarda para la
// respuesta pasa del 85 % del contexto (el umbral de "higiene de sesión" de Hermes).  Los mensajes recientes (hasta una
// quinta parte del contexto, empezando en un mensaje del usuario) se quedan tal cual; los del medio los resume el propio
// modelo, por trozos si no caben de una vez (cada trozo actualiza el resumen).
template <class M>
Compactacion compactar_conversacion(M & motor, Chat & chat, const std::string & sistema, const NivelPensar & nivel,
                                    int max_tokens, bool forzar) {
    Compactacion res;
    const uint32_t ctx = motor.contexto();
    const size_t n = chat.mensajes.size();
    if (ctx < 1024 || n < 3) return res;
    const size_t base = std::min<size_t>((size_t) std::max(0, chat.resumidos), n);
    auto tok = [&](const Mensaje & m) { return motor.tokens_de(m.texto) + 8; };  // + las marcas de la plantilla
    int ocupa = motor.tokens_de(sistema_con_resumen(sistema, chat)) + 16;
    for (size_t i = base; i < n; ++i) ocupa += tok(chat.mensajes[i]);
    if (!forzar && ocupa + reserva_respuesta(ctx, nivel, max_tokens) <= (int) ((double) ctx * 0.85)) return res;

    // La cola que se queda: lo más reciente, hasta 1/5 del contexto, y que empiece con un mensaje del usuario.  Pedida a
    // mano (/compactar), solo el último intercambio.
    size_t cola = n;
    for (int t = 0; cola > base && !forzar;) {
        const int x = tok(chat.mensajes[cola - 1]);
        if (cola < n && t + x > (int) ctx / 5) break;
        t += x;
        --cola;
    }
    while (cola < n && chat.mensajes[cola].rol != "user") ++cola;
    if (cola >= n) {  // como poco, el último mensaje del usuario
        cola = n - 1;
        while (cola > base && chat.mensajes[cola].rol != "user") --cola;
    }
    if (cola < base + 2) return res;  // nada que resumir: si aún no cabe, el motor olvida como siempre

    // Sitio para el resumen: lo que queda bajo el 85 % del contexto con la respuesta, las instrucciones, el aviso de
    // "solo referencia" y la cola.  Si casi no queda, no se compacta (el motor olvida como siempre).
    int ocupa_cola = 0;
    for (size_t i = cola; i < n; ++i) ocupa_cola += tok(chat.mensajes[i]);
    const int sitio = (int) ((double) ctx * 0.85) - reserva_respuesta(ctx, nivel, max_tokens) - motor.tokens_de(sistema) -
                      motor.tokens_de(kPrefijoResumen) - ocupa_cola - 32;
    if (sitio < 96) return res;

    const auto t0 = std::chrono::steady_clock::now();
    std::vector<Mensaje> medio(chat.mensajes.begin() + (long) base, chat.mensajes.begin() + (long) cola);
    int tokens_medio = 0;
    for (const auto & m : medio) tokens_medio += tok(m);
    const int objetivo = std::clamp(tokens_medio / 5, std::min(128, sitio), std::min(sitio, std::max(256, std::min((int) ctx / 8, 2000))));
    const int max_resumen = std::min(sitio, objetivo * 3 / 2);
    std::printf("%s🗜 Compacting the chat%s: summarizing %zu old messages…%s\n", TENUE,
                forzar ? "" : " (it almost doesn't fit in the context)", medio.size(), RESET);
    std::fflush(stdout);

    // Los turnos en texto, sin razonamientos.  Las salidas viejas de herramientas, recortadas (la poda previa de Hermes).
    std::vector<std::string> turnos;
    for (const auto & m : medio) {
        if (g_para_nube && m.local) continue;  // 🔒
        std::string t = recortar(m.texto);
        if (m.rol == "user" && empieza(t, "[resultado de ")) t = cortar(t, 300) + " [salida antigua de herramienta recortada]";
        turnos.push_back((m.rol == "user" ? "USUARIO: " : "IA: ") + t);
    }
    std::string resumen = g_para_nube && chat.resumen_local ? std::string() : chat.resumen;
    if (turnos.empty()) return res;
    bool fallo = false;
    NivelPensar sin_pensar;
    sin_pensar.nombre = "no";
    for (size_t i = 0; i < turnos.size() && !fallo;) {
        const bool actualizar = !resumen.empty();
        const std::string ins = instrucciones_resumen(actualizar, objetivo);
        // Lo que cabe en esta llamada: el contexto, menos el resumen que escribe, las instrucciones, el resumen anterior y
        // un margen.  Un turno que no cabe solo se recorta por el centro (≈ 3 letras por token).
        const int cabe = (int) ctx - max_resumen - motor.tokens_de(ins) - motor.tokens_de(resumen) - 256;
        if (cabe < 128) { fallo = true; break; }
        std::string trozo;
        int usados = 0;
        while (i < turnos.size()) {
            std::string t = turnos[i];
            int x = motor.tokens_de(t) + 2;
            if (x > cabe && usados == 0) {
                t = sin_centro(t, (size_t) cabe * 3);
                x = motor.tokens_de(t) + 2;
            }
            if (usados + x > cabe && usados > 0) break;
            trozo += t + "\n\n";
            usados += x;
            ++i;
        }
        const std::string fuente = actualizar ? "RESUMEN ANTERIOR:\n" + resumen + "\n\nTURNOS NUEVOS QUE INCORPORAR:\n" + trozo
                                              : "TURNOS QUE RESUMIR:\n" + trozo;
        std::vector<Mensaje> h(1);
        h[0].rol = "user";
        h[0].texto = fuente;
        int olv = 0;
        g_callado = true;
        const Respuesta r = motor.responder(h, ins, sin_pensar, max_resumen, olv);
        g_callado = false;
        const std::string nuevo = recortar(r.texto);
        if (r.parada || (!r.error.empty() && nuevo.empty()) || nuevo.size() < 40) fallo = true;
        else resumen = nuevo;
    }
    if (fallo) {
        std::vector<Mensaje> los;
        for (const auto & m : medio) if (!g_para_nube || !m.local) los.push_back(m);
        resumen = resumen_de_respaldo(los, g_para_nube && chat.resumen_local ? std::string() : chat.resumen, (size_t) max_resumen * 3);
        res.respaldo = true;
    }
    // (≈ 3 letras por token; si el modelo se pasó del sitio, sin su centro)
    for (int k = 0; k < 4 && motor.tokens_de(resumen) > sitio; ++k) resumen = sin_centro(resumen, resumen.size() * 3 / 4);
    chat.resumen = resumen;
    chat.resumen_local = !g_para_nube;
    chat.resumidos = (int) cola;
    chat.olvidados = 0;
    ++chat.compactaciones;
    res.hecha = true;
    res.mensajes = (int) medio.size();
    res.tokens_antes = tokens_medio;
    res.tokens_resumen = motor.tokens_de(resumen);
    res.segundos = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("%s🗜 Chat compacted (like Hermes Agent): %d messages (~%d tokens) summarized in ~%d tokens%s · "
                "compaction no. %d · %.0f s%s\n", TENUE, res.mensajes, res.tokens_antes, res.tokens_resumen,
                res.respaldo ? " (fallback summary: the model couldn't summarize)" : "", chat.compactaciones, res.segundos, RESET);
    return res;
}

}  // namespace cece
