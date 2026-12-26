// titulos.hpp - 🏷 El nombre de cada conversación lo pone la IA, después de contestar.
//
// Se le pide al mismo modelo con un mensaje más al final de la conversación (así aprovecha lo que ya tiene leído) y sin
// pensar.  Hasta que llega, o si no lo da, vale el principio de lo que escribiste.
#pragma once

#include <mutex>
#include <sstream>
#include <string>

#include "chats.hpp"

namespace cece {

inline const char * kPedirTitulo =
    "[Notice from the app, not from the user] Name this conversation: reply with ONLY a title of 2 to 6 words that says what it is about, in the language "
    "the user writes in. Don't copy the user's sentence, don't answer it again, no quotes, no final period, no tools.";

// ¿Hay que pedirlo?  Una vez por conversación, cuando ya contestó.
inline bool falta_titulo(const Chat & c) {
    return !c.titulo_ia && !c.mensajes.empty() && c.mensajes.back().rol == "assistant" && !recortar(c.mensajes.back().texto).empty();
}

// Lo que dijo el modelo, en limpio.  "" si no vale como título.
inline std::string limpiar_titulo(const std::string & dicho) {
    std::string t;
    std::istringstream in(dicho);
    for (std::string l; std::getline(in, l);)
        if (l = recortar(l); !l.empty()) { t = l; break; }
    if (t.empty() || t[0] == '<' || t[0] == '{' || t[0] == '`' || t[0] == '|') return "";  // (una herramienta, código)
    const auto quitar = [&](const char * a) { if (empieza(t, a)) t = recortar(t.substr(std::string(a).size())); };
    for (const char * a : {"#", "#", "#", "**", "- ", "* "}) quitar(a);
    for (const char * a : {"title:", "titulo:", "título:", "titre:", "titel:", "nombre:"})
        if (empieza(minus(t), a)) { t = recortar(t.substr(std::string(a).size())); break; }
    static const char * kComillas[] = {"\"", "'", "«", "»", "“", "”", "‘", "’", "*", "_", "`"};
    for (bool otra = true; otra;) {
        otra = false;
        for (const char * c : kComillas) {
            const std::string s = c;
            if (t.size() > s.size() && empieza(t, s)) { t = recortar(t.substr(s.size())); otra = true; }
            if (t.size() > s.size() && t.compare(t.size() - s.size(), s.size(), s) == 0) { t = recortar(t.substr(0, t.size() - s.size())); otra = true; }
        }
        if (t.size() > 1 && (t.back() == '.' || t.back() == ':') && t[t.size() - 2] != '.') { t.pop_back(); otra = true; }
    }
    int palabras = 0;
    for (size_t i = 0; i < t.size(); ++i) palabras += t[i] != ' ' && (i == 0 || t[i - 1] == ' ');
    if (t.empty() || palabras > 14 || t.size() > 140) return "";  // (contestó otra cosa)
    return cortar(t, 70);
}

// Para quien cobra por lo que lee (los modelos por internet): solo el principio, no la conversación entera.
inline Mensaje titulo_en_corto(const Chat & c) {
    Mensaje r;
    r.rol = "user";
    std::string suyo;
    for (const auto & m : c.mensajes)
        if (m.rol == "user" && !(g_para_nube && m.local)) { suyo = m.adjunto < m.texto.size() ? m.texto.substr(m.adjunto) : m.texto; break; }
    r.texto = "[The user]\n" + cortar(suyo, 1500) + "\n\n[The answer]\n" + (g_para_nube && c.mensajes.back().local ? std::string() : cortar(c.mensajes.back().texto, 1500)) + "\n\n" + kPedirTitulo;
    return r;
}

// ¿Ya es el definitivo?  Con un «hola» a secas, no: se vuelve a poner cuando se sepa de qué va.
inline bool titulo_definitivo(const Chat & c) {
    int suyos = 0;
    size_t letras = 0;
    for (const auto & m : c.mensajes)
        if (m.rol == "user" && !empieza(m.texto, "<tool_response>") && !empieza(m.texto, "[resultado de ")) { ++suyos; letras += m.texto.size(); }
    return suyos >= 2 || letras >= 15;
}

// Lo guarda en su chat (aunque entretanto se haya seguido hablando en él: solo cambia el título).
inline bool poner_titulo(const std::string & id, const std::string & titulo, bool definitivo) {
    std::lock_guard<std::recursive_mutex> l(mu_chats());
    Chat c;
    if (!cargar_chat(id, c)) return false;
    c.titulo = titulo;
    c.titulo_ia = definitivo;
    titulos_puestos()[id] = {titulo, definitivo};
    return escribir_chat(c);
}

}  // namespace cece
