// continuar.hpp - ➡️ Una respuesta que se queda sin sitio sigue sola hasta acabar.
//
// Cuando el contexto (o el tope de salida de una API) se acaba a mitad de una respuesta, se vuelve a preguntar al modelo
// con lo último que escribió y se le pide que siga justo por ahí.  Para unir bien los trozos se le pide que empiece
// repitiendo sus últimas palabras: esa repetición se quita.  Quien lee ve una sola respuesta seguida.
// Si pusiste tú un máximo (--max, max_tokens), se respeta: ahí se para.
#pragma once

#include "compactar.hpp"

#include <functional>
#include <string>
#include <vector>

namespace cece {

// Las últimas palabras de un texto (unas 8, de la última línea con algo), tal cual.
inline std::string ultimas_palabras(const std::string & t) {
    size_t fin = t.size();
    while (fin > 0 && (unsigned char) t[fin - 1] <= ' ') --fin;
    size_t ini = fin;
    int palabras = 0;
    while (ini > 0 && fin - ini < 90) {
        const char c = t[ini - 1];
        if (c == '\n') break;
        if (c == ' ' && ++palabras >= 8) break;
        --ini;
    }
    while (ini < fin && (((unsigned char) t[ini] & 0xC0) == 0x80 || t[ini] == ' ')) ++ini;  // (sin partir un carácter)
    return t.substr(ini, fin - ini);
}

// Cuántos caracteres del principio de `ini` ya están al final de `fin`.
inline size_t repetido(const std::string & fin, const std::string & ini) {
    const std::string ancla = ultimas_palabras(fin);
    size_t a = 0;
    while (a < ini.size() && (unsigned char) ini[a] <= ' ') ++a;
    // Lo pedido: empieza repitiendo sus últimas palabras (quizá con «…» o comillas delante).
    if (ancla.size() >= 4)
        if (const size_t p = ini.find(ancla); p != std::string::npos && p <= a + 12) return p + ancla.size();
    // Repitió otro trozo del final, más largo o más corto.
    for (size_t k = std::min({fin.size(), ini.size() - a, (size_t) 600}); k >= 12; --k)
        if (fin.compare(fin.size() - k, k, ini, a, k) == 0) return a + k;
    // Se cortó a mitad de una palabra y la vuelve a escribir entera.
    size_t p = fin.size();
    const auto letra = [](unsigned char c) { return std::isalnum(c) || c >= 0x80; };
    while (p > 0 && letra((unsigned char) fin[p - 1])) --p;
    const std::string medio = fin.substr(p);
    if (medio.size() >= 3 && ini.compare(a, medio.size(), medio) == 0) return a + medio.size();
    return 0;
}

// `responder`: (mensajes, sistema, nivel, max_tokens, olvidados) → Respuesta, con cualquier motor.
template <class R>
Respuesta responder_entero(R && responder, uint32_t ctx, const std::function<int(const std::string &)> & tokens, const std::vector<Mensaje> & mensajes,
                           const std::string & sistema, const NivelPensar & nivel, int max_tokens, int & olvidados) {
    DestinoTrozo * const fuera = g_destino;
    std::string escrito;  // la respuesta tal como salió (la del motor viene sin los espacios de los extremos)
    DestinoTrozo apuntar = [&](const std::string & s, bool razon) {
        if (!razon) escrito += s;
        return (*fuera)(s, razon);
    };
    if (fuera) g_destino = &apuntar;
    Respuesta r = responder(mensajes, sistema, nivel, max_tokens, olvidados);
    g_destino = fuera;
    if (escrito.empty()) escrito = r.texto;
    if (!r.cortada || max_tokens > 0) return r;

    NivelPensar sin_pensar;
    sin_pensar.nombre = "no";
    int vueltas = 0;
    while (r.cortada && !r.parada && !r.bucle && !r.texto.empty() && vueltas < 40 && r.tokens < 65536 && !hay_que_parar()) {  // (el tope: un modelo que no sabe acabar)
        ++vueltas;
        // Lo que ve ahora: la pregunta, el final de lo escrito (un cuarto del contexto) y, si cabe, lo anterior.
        const int sitio = std::max(256, (int) ctx / 2 - tokens(sistema));
        std::string cola = escrito;
        const int max_cola = std::max(128, sitio / 2);
        while (cola.size() > 400 && tokens(cola) > max_cola) {
            size_t i = cola.size() / 4;
            while (i < cola.size() && ((unsigned char) cola[i] & 0xC0) == 0x80) ++i;
            cola = cola.substr(i);
        }
        if (cola.size() < escrito.size()) cola = "[…] " + cola;
        std::vector<Mensaje> v;
        int van = tokens(cola) + 96;
        for (size_t i = mensajes.size(); i-- > 0;) {
            Mensaje m = mensajes[i];
            const bool pregunta = v.empty();
            if (pregunta && tokens(m.texto) > sitio / 2) m.texto = sin_centro(m.texto, std::max<size_t>(600, m.texto.size() * (size_t) (sitio / 2) / (size_t) std::max(1, tokens(m.texto))));
            van += tokens(m.texto) + 8;
            if (!pregunta && van > sitio) break;
            v.insert(v.begin(), m);
        }
        while (v.size() > 1 && v.front().rol != "user") v.erase(v.begin());
        Mensaje ia, pide;
        ia.rol = "assistant";
        ia.texto = cola;
        pide.rol = "user";
        pide.texto = "[System note] Your answer was cut because it ran out of room. Continue it from exactly where it stopped, in the same language and "
                     "format. Start by repeating these last words exactly as they are, and go straight on: «" + ultimas_palabras(escrito) +
                     "». Don't start again, don't greet and don't mention the cut. If it was already finished, repeat only those words.";
        v.push_back(ia);
        v.push_back(pide);

        // El principio se guarda hasta saber qué repite; después, todo sale según llega.
        std::string espera, nuevo;
        bool unido = false;
        const auto sacar = [&](const std::string & s) {
            if (s.empty()) return true;
            nuevo += s;
            escrito += s;
            if (fuera) return (*fuera)(s, false);
            if (!g_callado) { std::printf("%s", s.c_str()); std::fflush(stdout); }
            return true;
        };
        const auto unir = [&]() {
            unido = true;
            std::string t = espera.substr(repetido(escrito, espera));
            espera.clear();
            return sacar(t);
        };
        DestinoTrozo d = [&](const std::string & s, bool razon) {
            if (razon || s.empty()) return fuera ? (*fuera)(s, razon) : true;
            if (unido) return sacar(s);
            espera += s;
            return espera.size() < 260 ? (fuera ? (*fuera)("", false) : true) : unir();
        };
        g_destino = &d;
        int olv = 0;
        const Respuesta x = responder(v, sistema, sin_pensar, 0, olv);
        if (!unido) unir();
        g_destino = fuera;
        // (la velocidad, la de escribir: lo que se tarda en volver a leer no cuenta)
        if (r.tok_s > 0 && x.tok_s > 0 && r.tokens + x.tokens > 0) r.tok_s = (r.tokens + x.tokens) / (r.tokens / r.tok_s + x.tokens / x.tok_s);
        r.tokens += x.tokens;
        r.segundos += x.segundos;
        r.parada = x.parada;
        r.bucle = x.bucle;
        r.cortada = x.cortada;
        r.continuaciones = vueltas;
        if (!x.error.empty()) { r.error = nuevo.empty() ? x.error : ""; break; }
        if (recortar(nuevo).empty()) { r.cortada = false; break; }  // (ya había acabado)
    }
    if (vueltas > 0) {
        r.texto = recortar(escrito);
        if (r.bucle && VigiaBucle::quitar_repeticion(r.texto)) r.texto = recortar(r.texto);
        if (r.tok_s <= 0 && r.segundos > 0) r.tok_s = r.tokens / r.segundos;
    }
    return r;
}

// Con un motor de los nuestros (o el de «servir»).
template <class M>
Respuesta responder_entero(M & motor, const std::vector<Mensaje> & mensajes, const std::string & sistema, const NivelPensar & nivel, int max_tokens,
                           int & olvidados) {
    return responder_entero([&](const std::vector<Mensaje> & v, const std::string & s, const NivelPensar & n, int max, int & olv) { return motor.responder(v, s, n, max, olv); },
                            motor.contexto(), [&](const std::string & t) { return motor.tokens_de(t); }, mensajes, sistema, nivel, max_tokens, olvidados);
}

}  // namespace cece
