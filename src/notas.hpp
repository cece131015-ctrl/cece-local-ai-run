// notas.hpp - 🧠 la IA anota sola lo que conviene recordar de ti: lo que cuentas y lo que haces.
//
// Después de contestar, sin preguntar y sin hacer esperar, el mismo modelo mira lo último que dijiste y escribe lo que servirá en otras
// conversaciones (tu nombre, tus gustos, tus proyectos, cómo quieres las cosas).  Si escribes otra cosa mientras, lo deja para luego.
//   · Se ve y se borra en «Memory»; se apaga con «cece settings notas no».
//   · Lo dicho a un modelo de este equipo lo anota ese modelo y no lo ve ninguna empresa (memoria.hpp).
//   · Claves, números de tarjetas y cosas así no se anotan nunca, las escriba quien las escriba.
#pragma once

#include "api_ia.hpp"
#include "chats.hpp"
#include "compactar.hpp"
#include "memoria.hpp"

#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace cece {

// ¿Cuenta algo de quien escribe?  Lo que no («capital de Francia») no merece otra vuelta del modelo.
inline bool cuenta_algo(const std::string & texto) {
    static const std::set<std::string> suyas = {
        // español, inglés, portugués, francés, italiano, alemán
        "yo", "me", "mi", "mis", "mí", "mío", "mía", "conmigo", "soy", "estoy", "tengo", "vivo", "trabajo", "estudio", "quiero", "prefiero", "gusta", "gustan", "encanta", "odio", "uso", "hago", "llamo", "nuestro", "nuestra",
        "nosotros", "siempre", "nunca", "necesito", "voy", "suelo", "compré", "tenemos", "somos", "i", "i'm", "im", "i've", "my", "mine", "we", "our", "always", "never", "prefer", "eu", "meu", "minha", "sou", "tenho", "gosto",
        "je", "j'ai", "mon", "ma", "mes", "nous", "notre", "io", "mio", "mia", "sono", "ho", "ich", "mein", "meine", "bin", "habe", "wir", "unser"};
    std::string p;
    for (const char c : minus(texto) + " ") {
        if (std::isalnum((unsigned char) c) || (unsigned char) c >= 0x80 || c == '\'') { p += c; continue; }
        if (suyas.count(p)) return true;
        p.clear();
    }
    return false;
}

// Lo que no se guarda aunque el modelo lo escriba: claves, tarjetas, documentos, cuentas.
inline bool es_secreto(const std::string & t_in) {
    const std::string t = minus(t_in);
    for (const char * x : {"contraseña", "password", "passwd", "api key", "api_key", "clave de api", "token de acceso", "access token", "secret key", " pin ", "cvv", "iban"}) if (contiene(" " + t + " ", x)) return true;
    static const std::regex largo("[A-Za-z0-9_\\-]{24,}"), dni("\\b[0-9]{8}[ -]?[a-z]\\b"), prefijo("\\b(sk|pk|gsk|ghp|xox[abp]|hf)[-_][a-z0-9_\\-]{8,}");
    for (std::sregex_iterator i(t.begin(), t.end(), largo), fin; i != fin; ++i) {  // (una clave mezcla letras y números; el nombre de un modelo lleva guiones y palabras)
        const std::string x = i->str();
        int cambios = 0, cifras = 0;
        for (size_t k = 1; k < x.size(); ++k) cambios += (std::isdigit((unsigned char) x[k]) != 0) != (std::isdigit((unsigned char) x[k - 1]) != 0);
        for (const char c : x) cifras += std::isdigit((unsigned char) c) != 0;
        if (cambios >= 6 && cifras >= 4 && std::count(x.begin(), x.end(), '-') + std::count(x.begin(), x.end(), '_') < 3) return true;
    }
    if (std::regex_search(t, dni) || std::regex_search(t, prefijo)) return true;
    int cifras = 0;  // (13 a 19 cifras seguidas, con espacios o guiones: una tarjeta o una cuenta)
    for (const char c : t + "x") {
        if (std::isdigit((unsigned char) c)) { ++cifras; continue; }
        if ((c == ' ' || c == '-') && cifras > 0) continue;
        if (cifras >= 13) return true;
        cifras = 0;
    }
    return false;
}

inline std::string pedir_notas(const std::vector<DatoMemoria> & sabidas, bool para_nube) {
    std::string s =
        "[Notice from the app, not from the user] Keep your long-term memory about the user up to date. From what the user said and did in the last messages, write what will still be useful in other "
        "conversations weeks from now: who they are, what they work on or study, their projects, devices, tastes, people they mention, and how they like things done.\n"
        "- One fact per line, starting with «+ », short, in the user's language and in the third person: «+ Se llama Ana», «+ Está haciendo un juego de naves en HTML».\n"
        "- If something you had noted has changed, first a line «- » with that note copied exactly, and then the new one.\n"
        "- Only what the user says or does. No guesses, nothing about you, nothing that matters only today, and not what they merely ask about.\n"
        "- Never: passwords, keys, card or document numbers, health, religion, politics, sex life, or anything they ask you not to remember.\n"
        "- At most three. If there's nothing new, answer only NONE. No tools, nothing else.";
    std::string ya;
    for (size_t i = sabidas.size(); i-- > 0 && ya.size() < 2000;)
        if (!para_nube || sabidas[i].nube) ya = "- " + sabidas[i].texto + "\n" + ya;
    if (!ya.empty()) s += "\n\nAlready noted (don't repeat it):\n" + recortar(ya);
    return s;
}

// Lo que se parece tanto a otra nota que es la misma: comparten casi todas las palabras.
inline bool misma_nota(const std::string & a, const std::string & b) {
    const auto palabras = [](const std::string & t) {
        std::set<std::string> r;
        std::string p;
        for (const char c : minus(t) + " ") {
            if (std::isalnum((unsigned char) c) || (unsigned char) c >= 0x80) p += c;
            else { if (p.size() >= 3 || (!p.empty() && std::isdigit((unsigned char) p[0]))) r.insert(p); p.clear(); }
        }
        return r;
    };
    const auto x = palabras(a), y = palabras(b);
    if (x.empty() || y.empty()) return minus(recortar(a)) == minus(recortar(b));
    size_t comunes = 0;
    for (const auto & p : x) comunes += y.count(p);
    return comunes * 10 >= std::min(x.size(), y.size()) * 9 && comunes * 10 >= std::max(x.size(), y.size()) * 6;
}

// Pone en la memoria lo que dijo el modelo.  Devuelve lo nuevo (para enseñarlo).
inline std::vector<std::string> aplicar_notas(const std::string & dicho, bool nube) {
    std::vector<std::string> mas, menos, nuevas;
    std::istringstream in(dicho);
    for (std::string l; std::getline(in, l);) {
        l = recortar(l);
        if (l.size() < 3) continue;
        const bool pone = empieza(l, "+"), quita = !pone && (empieza(l, "- ") || empieza(l, "−"));
        if (!pone && !quita) continue;
        std::string t = recortar(l.substr(quita && empieza(l, "−") ? std::string("−").size() : 1));
        if (empieza(t, "«") && t.size() > 4 && t.compare(t.size() - 2, 2, "»") == 0) t = recortar(t.substr(2, t.size() - 4));
        while (!t.empty() && t.back() == '.') t.pop_back();
        if (t.size() < 4 || t.size() > 260 || contiene(t, "<tool_call>") || minus(t) == "none") continue;
        (pone ? mas : menos).push_back(t);
    }
    if (mas.empty() && menos.empty()) return nuevas;
    std::lock_guard<std::recursive_mutex> l(mu_memoria());
    auto v = cargar_memoria();
    bool cambia = false;
    if (!mas.empty())  // (quitar, solo si es para poner otra cosa: que un modelo pequeño no borre tu memoria)
        for (const auto & t : menos)
            for (size_t i = 0; i < v.size(); ++i)
                if (minus(v[i].texto) == minus(t) && v[i].sola && (v[i].nube || !nube)) { v.erase(v.begin() + (std::ptrdiff_t) i); cambia = true; break; }
    size_t van = 0;
    for (const auto & t : mas) {
        if (van >= 3) break;
        if (es_secreto(t)) continue;
        bool esta = false;
        for (auto & d : v)
            if (misma_nota(d.texto, t)) {
                esta = true;
                if (nube && !d.nube && minus(d.texto) == minus(t)) { d.nube = true; cambia = true; }
                if (d.nube || !nube) break;
                esta = false;  // (la sabe solo este equipo: para las de internet es otra)
            }
        if (esta || !memoria_anadir(v, t, nube, true)) continue;
        ++van;
        cambia = true;
        nuevas.push_back(t);
    }
    if (cambia && !guardar_memoria(v)) nuevas.clear();
    return nuevas;
}

// Lo que hay que mirar de un chat: lo que has dicho desde la última vez y lo que se hizo.  Vacío: nada.
inline std::string lo_que_cuenta(const Chat & c) {
    std::string dicho, hecho;
    bool algo = false;
    std::set<std::string> vistos;
    for (size_t i = (size_t) std::clamp<int>(c.anotados, 0, (int) c.mensajes.size()); i < c.mensajes.size(); ++i) {
        const Mensaje & m = c.mensajes[i];
        if (g_para_nube && m.local) continue;  // 🔒
        if (m.rol == "user" && !contiene(m.texto, "<tool_response>") && !empieza(m.texto, "[resultado de ")) {
            const std::string t = recortar(m.adjunto < m.texto.size() ? m.texto.substr(m.adjunto) : m.texto);
            algo = algo || cuenta_algo(t);
            dicho += "- " + sin_centro(t, 1200) + "\n";
        } else if (m.rol == "assistant") {
            if (!contiene(m.texto, "escribir_archivo") && !contiene(m.texto, "editar_archivo")) continue;
            std::string resto;
            for (const auto & ll : extraer_llamadas(m.texto, resto, {})) {
                if ((ll.nombre != "escribir_archivo" && ll.nombre != "editar_archivo") || !ll.args.is_object() || !ll.args.contains("ruta") || !ll.args["ruta"].is_string()) continue;
                const std::string f = cortar(ll.args["ruta"].get<std::string>(), 120);
                if (vistos.size() < 12 && vistos.insert(f).second) hecho += (hecho.empty() ? "" : ", ") + f;
            }
        }
    }
    if (dicho.empty() || (!algo && hecho.empty())) return "";
    if (dicho.size() > 6000) dicho = "…" + dicho.substr(dicho.size() - 6000);
    std::string s = "[What the user said]\n" + dicho;
    if (!hecho.empty()) s += "\n[What was done for them]\nFiles written: " + hecho + (c.carpeta.empty() ? "" : " (in the folder «" + ruta_txt(ruta(c.carpeta).filename()) + "»)") + "\n";
    return s;
}

// Hasta dónde se ha mirado (en su archivo, aunque entretanto se haya seguido hablando).
inline void poner_anotados(const std::string & id, int n) {
    std::lock_guard<std::recursive_mutex> l(mu_chats());
    Chat c;
    if (!cargar_chat(id, c) || c.anotados >= n) return;
    c.anotados = n;
    escribir_chat(c);
}

}  // namespace cece
