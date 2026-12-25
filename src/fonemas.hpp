// fonemas.hpp - 🗣 Del español escrito a los sonidos que lee la voz (Kokoro), con los símbolos del alfabeto fonético.
//
// La voz trae el paso de texto a sonidos solo para el inglés.  El español se lee casi como se escribe: aquí están sus reglas
// (acentos, diptongos, b/d/g suaves entre vocales, la n antes de b, p, g…), y antes, los números, las siglas y los signos.
// Los símbolos y las costumbres son los de espeak-ng, con el que aprendió a hablar; no lo usa ni lo lleva.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace cece::voz {

// ------------------------------------------------------------------ letras
inline std::vector<uint32_t> letras_de(const std::string & s) {
    std::vector<uint32_t> r;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char) s[i];
        const int n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        uint32_t u = n == 1 ? c : n == 2 ? c & 0x1F : n == 3 ? c & 0x0F : c & 0x07;
        for (int k = 1; k < n && i + (size_t) k < s.size(); ++k) u = (u << 6) | ((unsigned char) s[i + (size_t) k] & 0x3F);
        r.push_back(u);
        i += (size_t) n;
    }
    return r;
}
inline void a_utf8(std::string & s, uint32_t u) {
    if (u < 0x80) s += (char) u;
    else if (u < 0x800) { s += (char) (0xC0 | (u >> 6)); s += (char) (0x80 | (u & 0x3F)); }
    else if (u < 0x10000) { s += (char) (0xE0 | (u >> 12)); s += (char) (0x80 | ((u >> 6) & 0x3F)); s += (char) (0x80 | (u & 0x3F)); }
    else { s += (char) (0xF0 | (u >> 18)); s += (char) (0x80 | ((u >> 12) & 0x3F)); s += (char) (0x80 | ((u >> 6) & 0x3F)); s += (char) (0x80 | (u & 0x3F)); }
}
inline uint32_t a_minuscula(uint32_t u) {
    if (u >= 'A' && u <= 'Z') return u + 32;
    if (u >= 0xC0 && u <= 0xDE && u != 0xD7) return u + 32;
    return u;
}
inline bool es_letra(uint32_t u) { return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= 0xC0 && u <= 0x24F && u != 0xD7 && u != 0xF7); }
inline bool es_cifra(uint32_t u) { return u >= '0' && u <= '9'; }

// ------------------------------------------------------------------ números
inline std::string numero_es(uint64_t n, bool ante_nombre = false) {  // (ante_nombre: «veintiún mil», «un millón»)
    static const char * u[] = {"cero", "uno", "dos", "tres", "cuatro", "cinco", "seis", "siete", "ocho", "nueve", "diez", "once", "doce", "trece", "catorce", "quince", "dieciséis",
                               "diecisiete", "dieciocho", "diecinueve", "veinte", "veintiuno", "veintidós", "veintitrés", "veinticuatro", "veinticinco", "veintiséis", "veintisiete", "veintiocho", "veintinueve"};
    static const char * d[] = {"", "", "", "treinta", "cuarenta", "cincuenta", "sesenta", "setenta", "ochenta", "noventa"};
    static const char * c[] = {"", "ciento", "doscientos", "trescientos", "cuatrocientos", "quinientos", "seiscientos", "setecientos", "ochocientos", "novecientos"};
    if (n < 30) return ante_nombre && n == 1 ? "un" : ante_nombre && n == 21 ? "veintiún" : u[n];
    if (n < 100) return std::string(d[n / 10]) + (n % 10 ? " y " + numero_es(n % 10, ante_nombre) : "");
    if (n == 100) return "cien";
    if (n < 1000) return std::string(c[n / 100]) + (n % 100 ? " " + numero_es(n % 100, ante_nombre) : "");
    if (n < 1000000) return (n / 1000 == 1 ? std::string("mil") : numero_es(n / 1000, true) + " mil") + (n % 1000 ? " " + numero_es(n % 1000, ante_nombre) : "");
    if (n < 1000000000000ull) {
        const uint64_t m = n / 1000000;
        return (m == 1 ? std::string("un millón") : numero_es(m, true) + " millones") + (n % 1000000 ? " " + numero_es(n % 1000000, ante_nombre) : "");
    }
    std::string r;  // (más largo que eso: cifra a cifra)
    for (char x : std::to_string(n)) r += (r.empty() ? "" : " ") + std::string(u[x - '0']);
    return r;
}

// ------------------------------------------------------------------ una palabra
struct Sonido {
    std::string f;       // sus símbolos
    bool vocal = false;  // núcleo de sílaba
    char de = 0;         // la vocal que es (a e i o u)
    bool tilde = false;
};

inline std::vector<Sonido> sonidos_de(const std::vector<uint32_t> & w) {
    std::vector<Sonido> r;
    const size_t n = w.size();
    const auto en = [&](size_t i) -> uint32_t { return i < n ? w[i] : 0; };
    const auto vocal_de = [](uint32_t c) -> char {
        switch (c) {
            case 'a': case 0xE1: case 0xE0: case 0xE2: case 0xE4: case 0xE3: case 0xE5: return 'a';
            case 'e': case 0xE9: case 0xE8: case 0xEA: case 0xEB: return 'e';
            case 'i': case 0xED: case 0xEC: case 0xEE: case 0xEF: return 'i';
            case 'o': case 0xF3: case 0xF2: case 0xF4: case 0xF6: case 0xF5: return 'o';
            case 'u': case 0xFA: case 0xFC: case 0xF9: case 0xFB: return 'u';
            default: return 0;
        }
    };
    const auto suave = [&](uint32_t c) { const char v = vocal_de(c); return v == 'e' || v == 'i'; };
    const auto mete = [&](const char * f) { r.push_back({f, false, 0, false}); };
    const auto vocal = [&](uint32_t c) {
        const char v = vocal_de(c);
        r.push_back({std::string(1, v), true, v, c == 0xE1 || c == 0xE9 || c == 0xED || c == 0xF3 || c == 0xFA});
    };
    for (size_t i = 0; i < n; ++i) {
        const uint32_t c = w[i], s = en(i + 1);
        if (vocal_de(c)) {
            if (c == 'i' && s == 'e' && (i == 0 || (i == 1 && w[0] == 'h'))) { mete("j"); continue; }  // hielo, hierba
            if (c == 'u' && vocal_de(s) && i == 1 && w[0] == 'h') { mete("w"); continue; }              // huevo, hueso
            vocal(c);
            continue;
        }
        switch (c) {
            case 'b': case 'v': mete("b"); break;
            case 'c':
                if (s == 'h') { mete("ʧ"); ++i; }
                else { mete(suave(s) ? "θ" : "k"); if (s == 'k') ++i; }
                break;
            case 0xE7: mete("θ"); break;
            case 'd': mete("d"); break;
            case 'f': mete("f"); break;
            case 'g':
                if (s == 'u' && suave(en(i + 2))) { mete("ɡ"); ++i; }
                else if (s == 0xFC) { mete("ɡ"); }
                else if (i == 0 && s == 'n') {}
                else mete(suave(s) ? "x" : "ɡ");
                break;
            case 'h': r.push_back({"", false, 'h', false}); break;  // (muda, pero separa: «prohibir»)
            case 'j': mete("x"); break;
            case 'k': mete("k"); break;
            case 'l':
                if (s == 'l' && vocal_de(en(i + 2))) { mete("ʎ"); ++i; }
                else { mete("l"); if (s == 'l') ++i; }
                break;
            case 'm': mete("m"); break;
            case 'n':
                if (s == 'y' && vocal_de(en(i + 2))) { mete("ɲ"); ++i; }
                else mete("n");
                break;
            case 0xF1: mete("ɲ"); break;
            case 'p':
                if (i == 0 && (s == 's' || s == 't')) break;
                if (s == 'h') { mete("f"); ++i; break; }
                mete(s == 't' ? "pː" : "p");
                break;
            case 'q': mete("k"); if (s == 'u') ++i; break;
            case 'r':
                if (s == 'r') { mete("r"); ++i; }
                else mete(i == 0 || en(i - 1) == 'n' || en(i - 1) == 'l' || en(i - 1) == 's' ? "r" : "ɾ");
                break;
            case 's': mete("s"); if (i == 0 && s == 'h') { ++i; r.back().f = "ʃ"; } break;
            case 't': mete("t"); if (s == 't' || s == 'h') ++i; break;
            case 'w': mete("w"); break;
            case 'x': mete(i == 0 ? "s" : "k"); if (i > 0) mete("s"); break;
            case 'y':
                if (n == 1) { r.push_back({"i", true, 'i', false}); break; }
                if (vocal_de(s)) mete("ʝ");
                else r.push_back({"i", true, 'i', false});
                break;
            case 'z': mete("θ"); if (s == 'z') ++i; break;
            default: break;
        }
    }
    return r;
}

// Los sonidos de una palabra, con su acento.  `atona`: de las que no lo llevan (el, de, que…).
inline std::string palabra_es(std::vector<uint32_t> w, bool atona = false) {
    for (size_t i = 0; i + 4 < w.size(); ++i)  // (la x de México, Texas y Oaxaca es una jota)
        if (w[i] == 'm' && (w[i + 1] == 'e' || w[i + 1] == 0xE9) && w[i + 2] == 'x' && w[i + 3] == 'i' && w[i + 4] == 'c') w[i + 2] = 'j';
    // Los adverbios en -mente tienen dos acentos: el de su adjetivo y el suyo.
    if (w.size() > 7) {
        const std::vector<uint32_t> cola(w.end() - 5, w.end());
        if (cola == std::vector<uint32_t>{'m', 'e', 'n', 't', 'e'} && (w[w.size() - 6] == 'a' || w[w.size() - 6] == 'l' || w[w.size() - 6] == 'e' || w[w.size() - 6] == 'r' || w[w.size() - 6] == 'z'))
            return palabra_es(std::vector<uint32_t>(w.begin(), w.end() - 5)) + "mˈente";
    }
    std::vector<Sonido> s = sonidos_de(w);
    const auto fuerte = [](const Sonido & x) { return x.vocal && (x.de == 'a' || x.de == 'e' || x.de == 'o'); };
    // Diptongos: la i y la u sin tilde, junto a otra vocal, no hacen sílaba.
    for (size_t i = 0; i < s.size(); ++i) {
        if (!s[i].vocal || s[i].tilde || (s[i].de != 'i' && s[i].de != 'u')) continue;
        const bool sigue = i + 1 < s.size() && s[i + 1].vocal, antes = i > 0 && s[i - 1].vocal;
        // (tras consonante + r o l, tras una r fuerte y la u tras l o r, se queda entera: «industria», «barrio», «luego»)
        const bool grupo = i >= 2 && !s[i - 1].vocal && !s[i - 2].vocal && (s[i - 1].f == "ɾ" || s[i - 1].f == "l") &&
                           (s[i - 2].f == "p" || s[i - 2].f == "b" || s[i - 2].f == "t" || s[i - 2].f == "d" || s[i - 2].f == "k" || s[i - 2].f == "ɡ" || s[i - 2].f == "f");
        const bool entera = grupo || (i > 0 && (s[i - 1].f == "r" || (s[i].de == 'u' && (s[i - 1].f == "ɾ" || s[i - 1].f == "l"))));
        if (s[i].de == 'i' && antes && i + 1 == s.size() && s[i - 1].de == 'u' && w.back() == 'y') { s[i].vocal = false; s[i].f = "j"; }  // muy
        else if (sigue && !antes && w.back() != 'y' && (fuerte(s[i + 1]) || s[i + 1].de != s[i].de)) { s[i].vocal = false; s[i].f = entera ? std::string(1, s[i].de) : s[i].de == 'i' ? "j" : "w"; }
        else if (sigue && !antes && fuerte(s[i + 1])) { s[i].vocal = false; s[i].f = entera ? std::string(1, s[i].de) : s[i].de == 'i' ? "j" : "w"; }
        else if (antes && !sigue && fuerte(s[i - 1]) && s[i - 1].tilde && w.back() != 'y') s[i].vocal = false;  // tenéis, estáis
        else if (antes && !sigue && fuerte(s[i - 1])) {
            s[i].vocal = false;  // (ai, ei, oi, au, eu: los símbolos con los que aprendió la voz)
            const char a = s[i - 1].de;
            if (s[i].de == 'i') { if (a == 'o') { s[i].f = "ɪ"; } else { s[i].f = ""; s[i - 1].f = a == 'a' ? "I" : "A"; } }
            else if (a == 'a') { s[i].f = ""; s[i - 1].f = "W"; }
            else if (a == 'o') s[i].f = "w";
            else s[i].f = "ʊ";
        } else if (antes && sigue && fuerte(s[i - 1])) { s[i].vocal = false; s[i].f = s[i].de == 'i' ? "ɪ" : "ʊ"; }
    }
    std::vector<size_t> nucleos;
    size_t tonica = std::string::npos;
    for (size_t i = 0; i < s.size(); ++i)
        if (s[i].vocal) { if (s[i].tilde) tonica = nucleos.size(); nucleos.push_back(i); }
    if (nucleos.empty()) { std::string r; for (const auto & x : s) r += x.f; return r; }
    if (tonica == std::string::npos) {
        const uint32_t u = w.back();
        const bool llana = u == 'n' || u == 's' || u == 'a' || u == 'e' || u == 'o' || u == 'i' || u == 'u';
        tonica = nucleos.size() == 1 ? 0 : llana ? nucleos.size() - 2 : nucleos.size() - 1;
        // («caray», «virrey», «agosto»: la y final cuenta como consonante)
    }
    // Un sonido según los de al lado.
    std::string r;
    for (size_t i = 0; i < s.size(); ++i) {
        std::string f = s[i].f;
        if (s[i].vocal) {
            size_t k = 0;
            while (nucleos[k] != i) ++k;
            const auto toca = [&](size_t d) { size_t j = i + 1; while (j < s.size() && s[j].f.empty()) ++j; j += d; return j < s.size() ? s[j].f : std::string(); };
            const bool acento = k == tonica && !atona;
            if (acento && f == "e" && toca(0) == "n" && !toca(1).empty() && !(i + 2 < s.size() && s[i + 2].vocal) && toca(1) != "j" && toca(1) != "w") f = "ɛ";
            if (acento) r += "ˈ";
            else if (!atona && k % 2 == 0 && k + 2 <= tonica) r += "ˌ";
            r += f;
            continue;
        }
        r += f;
    }
    return r;
}

// ------------------------------------------------------------------ del texto escrito a lo que se lee
// Fuera lo que no se dice en voz alta: código, tablas, enlaces, negritas, emojis.
inline std::string para_decir(const std::string & md) {
    std::string t;
    bool codigo = false;
    size_t i = 0;
    while (i <= md.size()) {
        const size_t f = std::min(md.find('\n', i), md.size());
        std::string l = md.substr(i, f - i);
        i = f + 1;
        const size_t a = l.find_first_not_of(" \t");
        l = a == std::string::npos ? "" : l.substr(a);
        if (l.rfind("```", 0) == 0) { codigo = !codigo; continue; }
        if (codigo || l.empty() || l[0] == '|') continue;
        while (!l.empty() && (l[0] == '#' || l[0] == '>')) l.erase(0, 1);
        if (l.size() > 1 && (l[0] == '-' || l[0] == '*' || l[0] == '+') && l[1] == ' ') l.erase(0, 2);
        const size_t fin = l.find_last_not_of(" \t\r");
        if (fin == std::string::npos) continue;
        l.resize(fin + 1);
        t += l;
        if (std::string(".,:;?!").find(l.back()) == std::string::npos) t += '.';  // (cada línea, su pausa)
        t += ' ';
    }
    std::string r;
    for (size_t k = 0; k < t.size();) {
        if (t[k] == '[') {  // [texto](enlace)
            const size_t c = t.find("](", k), d = c == std::string::npos ? c : t.find(')', c);
            if (d != std::string::npos) { r += t.substr(k + 1, c - k - 1); k = d + 1; continue; }
        }
        if (t.compare(k, 7, "http://") == 0 || t.compare(k, 8, "https://") == 0) {  // (de un enlace, solo de quién es)
            size_t d = t.find("//", k) + 2, e = d;
            while (e < t.size() && t[e] != ' ' && t[e] != ')' && t[e] != '>') ++e;
            std::string casa = t.substr(d, std::min(t.find('/', d), e) - d);
            if (casa.rfind("www.", 0) == 0) casa.erase(0, 4);
            r += casa;
            k = e;
            continue;
        }
        if (t[k] == '*' || t[k] == '`' || t[k] == '~') { ++k; continue; }
        r += t[k++];
    }
    return r;
}

// ¿Está en español?  Mira las palabras más corrientes de cada idioma: "es", "en" u otro ("").
inline std::string idioma_de(const std::string & texto) {
    static const std::set<std::string> es = {"el", "la", "los", "las", "de", "que", "y", "en", "un", "una", "es", "no", "se", "por", "con", "para", "del", "al", "lo", "como", "más", "pero", "sus",
                                             "ya", "o", "este", "sí", "porque", "esta", "cuando", "muy", "sin", "sobre", "también", "me", "hasta", "hay", "donde", "te", "tu", "yo", "hola", "qué", "está",
                                             "son", "si", "puedo", "gracias", "vale", "claro", "hecho", "listo", "he", "bueno", "ahora", "aquí"};
    static const std::set<std::string> en = {"the", "of", "and", "to", "in", "is", "you", "that", "it", "for", "on", "are", "with", "as", "i", "this", "be", "at", "or", "have", "from", "by", "what",
                                             "can", "your", "hi", "hello", "yes", "sure", "how", "an", "will", "do", "done", "i'm", "it's", "here", "we", "there", "not", "thanks"};
    static const std::set<std::string> otros = {"le", "les", "des", "et", "est", "dans", "pour", "vous", "je", "der", "die", "das", "und", "ist", "nicht", "ich", "ein", "il", "di", "che", "non", "per",
                                                "sono", "os", "um", "uma", "não", "com", "você", "na", "do", "da", "em", "els", "amb", "és", "és", "eta", "da", "ez", "e", "o", "que", "a"};
    std::map<std::string, int> n;
    std::string p;
    int raras = 0, ene = 0;
    const auto suma = [&]() {
        if (p.empty()) return;
        n["es"] += (int) es.count(p);
        n["en"] += (int) en.count(p);
        n[""] += (int) otros.count(p);
        p.clear();
    };
    for (uint32_t u : letras_de(texto)) {
        if (u > 0x24F && es_letra(u) == false && u < 0x2000) ++raras;  // (cirílico, árabe, griego…)
        if (u >= 0x3040 && u <= 0xD7FF) ++raras;                        // (chino, japonés, coreano)
        if (u == 0xF1 || u == 0xBF || u == 0xA1) ++ene;                  // ñ ¿ ¡
        if (es_letra(u) || u == '\'') a_utf8(p, a_minuscula(u));
        else suma();
    }
    suma();
    if (raras > 3) return "";
    const int e = n["es"] + 3 * ene;
    if (e == 0 && n["en"] == 0) return n[""] > 0 ? "" : "?";
    if (e >= n["en"] && e >= n[""]) return "es";
    return n["en"] >= n[""] ? "en" : "";
}

// Números, horas, siglas y signos, en palabras.
inline std::string con_palabras(const std::string & texto) {
    const std::vector<uint32_t> u = letras_de(texto);
    std::string r;
    const size_t n = u.size();
    const auto en = [&](size_t i) -> uint32_t { return i < n ? u[i] : 0; };
    const auto letra_nombre = [](uint32_t c) -> const char * {
        static const char * a[] = {"a", "be", "ce", "de", "e", "efe", "ge", "hache", "i", "jota", "ca", "ele", "eme", "ene", "o", "pe", "cu", "erre", "ese", "te", "u", "uve", "uve doble", "equis", "i griega", "zeta"};
        return c >= 'a' && c <= 'z' ? a[c - 'a'] : "";
    };
    static const std::map<std::string, const char *> kDicho = {  // (cómo se dicen aquí las de fuera)
        {"software", "sóftuer"}, {"hardware", "járduer"}, {"windows", "uíndous"}, {"python", "páiton"}, {"google", "gúguel"}, {"github", "guítjab"}, {"online", "onláin"}, {"wifi", "uífi"},
        {"facebook", "féisbuk"}, {"email", "imeil"}, {"iphone", "áifon"}, {"javascript", "yavascrip"}, {"minecraft", "máincraft"}, {"router", "rúter"}, {"app", "ap"}, {"apps", "aps"},
        {"apple", "ápel"}, {"youtube", "yutúb"}, {"streaming", "estrímin"}, {"gaming", "guéimin"}, {"gamer", "guéimer"}, {"live", "láif"}, {"claude", "clod"}, {"chatgpt", "chat ge pe te"},
        {"openai", "open ei ai"}, {"file", "fáil"}, {"update", "ápdeit"}, {"steam", "estím"}, {"game", "guéim"}, {"games", "guéims"}, {"web", "ueb"}, {"twitter", "tuíter"}, {"microsoft", "máicrosoft"},
        {"nvidia", "envidia"}, {"index", "índex"}, {"chunk", "chanc"}, {"bug", "bag"}, {"bugs", "bags"}, {"discord", "díscord"}, {"desktop", "désktop"}, {"laptop", "láptop"}, {"mouse", "máus"}, {"bluetooth", "blutuz"}, {"html", "hache te eme ele"}, {"ram", "ram"}, {"api", "api"}, {"apis", "apis"},
        {"sim", "sim"}, {"led", "led"}, {"gif", "guif"}, {"rom", "rom"}, {"ok", "okéi"}, {"js", "jota ese"}, {"ps", "pe ese"}, {"vs", "contra"}, {"etc", "etcétera"}, {"sr", "señor"},
        {"sra", "señora"}, {"dr", "doctor"}, {"dra", "doctora"}, {"ud", "usted"}, {"uds", "ustedes"}, {"ej", "ejemplo"}, {"pág", "página"}, {"núm", "número"}, {"tel", "teléfono"}, {"avda", "avenida"}};
    static const std::map<std::string, std::pair<const char *, const char *>> kUnidad = {
        {"kg", {"kilo", "kilos"}}, {"g", {"gramo", "gramos"}}, {"km", {"kilómetro", "kilómetros"}}, {"m", {"metro", "metros"}}, {"cm", {"centímetro", "centímetros"}}, {"mm", {"milímetro", "milímetros"}},
        {"l", {"litro", "litros"}}, {"ml", {"mililitro", "mililitros"}}, {"gb", {"giga", "gigas"}}, {"mb", {"mega", "megas"}}, {"kb", {"ka", "kas"}}, {"tb", {"tera", "teras"}}, {"h", {"hora", "horas"}},
        {"min", {"minuto", "minutos"}}, {"s", {"segundo", "segundos"}}, {"ms", {"milisegundo", "milisegundos"}}, {"hz", {"hercio", "hercios"}}, {"mhz", {"megahercio", "megahercios"}},
        {"ghz", {"gigahercio", "gigahercios"}}, {"w", {"vatio", "vatios"}}, {"fps", {"fotograma por segundo", "fotogramas por segundo"}}};
    static const char * kMes[] = {"enero", "febrero", "marzo", "abril", "mayo", "junio", "julio", "agosto", "septiembre", "octubre", "noviembre", "diciembre"};
    bool tras_numero = false, uno = false;
    const auto un_solo = [&]() {  // («un kilo», no «uno kilo»)
        while (!r.empty() && r.back() == ' ') r.pop_back();
        if (uno && r.size() >= 3 && r.compare(r.size() - 3, 3, "uno") == 0) r.pop_back();
        r += ' ';
    };
    for (size_t i = 0; i < n;) {
        const uint32_t c = u[i];
        if (es_cifra(c)) {
            size_t k = i;
            const auto entero = [&](size_t & q) { std::string x; while (es_cifra(en(q))) x += (char) u[q++]; return x; };
            std::string x = entero(k);
            while (x.size() <= 12 && en(k) == '.' && es_cifra(en(k + 1)) && es_cifra(en(k + 2)) && es_cifra(en(k + 3)) && !es_cifra(en(k + 4)) && k - i <= 3 + (x.size() > 3 ? 100 : 0)) {
                ++k;
                x += entero(k);
            }
            const auto di = [&](const std::string & y) { return y.size() > 12 || (y.size() == 9 && y[0] >= '6') || (y.size() > 1 && y[0] == '0') ? [&] { std::string z; for (char q : y) z += (z.empty() ? "" : " ") + numero_es((uint64_t) (q - '0')); return z; }() : numero_es(std::strtoull(y.c_str(), nullptr, 10)); };
            r += ' ';
            uno = x == "1";
            if (en(k) == ':' && es_cifra(en(k + 1)) && es_cifra(en(k + 2)) && !es_cifra(en(k + 3)) && x.size() <= 2) {  // 10:30
                size_t q = k + 1;
                const std::string y = entero(q);
                r += numero_es(std::strtoull(x.c_str(), nullptr, 10)) + (y == "00" ? "" : y == "30" ? " y media" : y == "15" ? " y cuarto" : " y " + numero_es(std::strtoull(y.c_str(), nullptr, 10)));
                k = q;
            } else if (en(k) == '/' && es_cifra(en(k + 1)) && x.size() <= 2) {  // 25/12, 25/12/2026, 3/4
                size_t q = k + 1;
                const std::string y = entero(q);
                const int d = std::atoi(x.c_str()), m = std::atoi(y.c_str());
                if (y.size() <= 2 && d >= 1 && d <= 31 && m >= 1 && m <= 12 && (y.size() == 2 || en(q) == '/')) {
                    r += (d == 1 ? "uno" : numero_es((uint64_t) d)) + " de " + kMes[m - 1];
                    if (en(q) == '/' && es_cifra(en(q + 1))) { ++q; r += " de " + di(entero(q)); }
                } else r += di(x) + " partido por " + di(y);
                k = q;
            } else if ((en(k) == ',' || en(k) == '.') && es_cifra(en(k + 1))) {  // 3,5 · 6.1 · 1.2.3
                r += di(x);
                while ((en(k) == ',' || en(k) == '.') && es_cifra(en(k + 1))) {
                    const bool coma = en(k) == ',';
                    size_t q = k + 1;
                    const std::string y = entero(q);
                    r += (coma ? " coma " : " punto ") + di(y);
                    k = q;
                }
                uno = false;
            } else if (en(k) == 0xBA || en(k) == 0xB0 || en(k) == 0xAA) {  // 1º, 2ª, 20°
                static const char * o[] = {"", "primer", "segund", "tercer", "cuart", "quint", "sext", "séptim", "octav", "noven", "décim"};
                const int v = std::atoi(x.c_str());
                if (en(k) == 0xB0) r += di(x) + (v == 1 ? " grado" : " grados");
                else r += v >= 1 && v <= 10 ? std::string(o[v]) + (en(k) == 0xAA ? "a" : "o") : di(x);
                ++k;
                if (en(k - 1) == 0xB0 && (en(k) == 'C' || en(k) == 'F') && !es_letra(en(k + 1))) ++k;
            } else r += di(x);
            r += ' ';
            i = k;
            tras_numero = true;
            continue;
        }
        if (es_letra(c)) {
            size_t k = i;
            std::string x, w;
            bool todas = true;
            while (es_letra(en(k))) { a_utf8(w, u[k]); a_utf8(x, a_minuscula(u[k])); todas = todas && a_minuscula(u[k]) != u[k]; ++k; }
            const size_t letras = k - i;
            const auto un = kUnidad.find(x);
            if (tras_numero && un != kUnidad.end()) {
                un_solo();
                r += uno ? un->second.first : un->second.second;
                if (en(k) == '/' && (en(k + 1) == 'h' || en(k + 1) == 's') && !es_letra(en(k + 2))) { r += en(k + 1) == 'h' ? " por hora" : " por segundo"; k += 2; }
            } else if (x == "p" && en(k) == '.' && (en(k + 1) == 'e' || en(k + 2) == 'e')) { r += "por "; ++k;  // p. ej.
            } else if (const auto it = kDicho.find(x); it != kDicho.end()) {
                r += it->second;
                if (en(k) == '.' && (x == "sr" || x == "sra" || x == "dr" || x == "dra" || x == "ud" || x == "uds" || x == "ej" || x == "pág" || x == "núm" || x == "tel" || x == "avda")) ++k;
            } else if (letras <= 6 && x != "y" && x.find_first_of("aeiouy\xC3") == std::string::npos) {  // sin vocales: letra a letra
                for (size_t q = i; q < k; ++q) { r += q > i ? " " : ""; r += letra_nombre(a_minuscula(u[q])); }
            } else if (todas && letras >= 2 && letras <= 5) {  // siglas: con pinta de palabra, enteras; si no, letra a letra
                size_t voc = 0, seguidas = 0, max = 0;
                for (char q : x) { const bool v = std::string("aeiou").find(q) != std::string::npos; voc += v; seguidas = v ? 0 : seguidas + 1; max = std::max(max, seguidas); }
                if (letras >= 4 && voc >= 1 && max <= 2) r += x;
                else for (size_t q = i; q < k; ++q) { r += (q > i ? " " : ""); const uint32_t m = a_minuscula(u[q]); if (*letra_nombre(m)) r += letra_nombre(m); else a_utf8(r, m); }
            } else r += x;
            i = k;
            tras_numero = false;
            continue;
        }
        switch (c) {
            case '%': r += " por ciento "; break;
            case 0x20AC: un_solo(); r += tras_numero && uno ? "euro " : "euros "; break;
            case '$': r += tras_numero ? " dólares " : " "; break;
            case '&': r += " y "; break;
            case '@': r += " arroba "; break;
            case '+': r += " más "; break;
            case '=': r += " igual a "; break;
            case '\n': r += ". "; break;
            case '.':
                if (es_letra(en(i + 1)) && i > 0 && es_letra(u[i - 1])) r += " punto ";  // huggingface.co, index.html
                else r += ".";
                break;
            case 0x2026: r += "…"; break;
            case 0x2014: case 0x2013: r += ", "; break;
            case '-': r += i > 0 && en(i + 1) != ' ' && u[i - 1] != ' ' ? " " : ", "; break;
            case ',': case ';': case ':': case '!': case '?': case '(': case ')': r += (char) c; break;
            default: r += ' ';
        }
        if (c != ' ' && c != 0xA0) tras_numero = false;
        ++i;
    }
    return r;
}

// Una frase entera en español, en los símbolos de la voz.
inline std::string fonemas_es(const std::string & texto) {
    // Las que no llevan acento al hablar; las de la segunda lista, solo uno flojo.
    static const std::set<std::string> atonas = {"el", "la", "los", "las", "de", "del", "al", "a", "en", "con", "por", "y", "e", "o", "u", "que", "si", "se", "me", "te", "le", "lo", "les", "nos", "os",
                                                 "su", "sus", "mi", "mis", "tu", "tus", "sin", "quien", "tras"};
    static const std::set<std::string> flojas = {"para", "como", "pero", "sobre", "desde", "hasta", "entre", "hacia", "cuando", "donde", "porque", "aunque", "mientras", "nuestro", "nuestra", "nuestros",
                                                 "nuestras", "vuestro", "vuestra", "vuestros", "vuestras", "ante", "bajo"};
    std::string r;
    bool espacio = false;
    const std::vector<uint32_t> u = letras_de(con_palabras(texto));
    for (size_t i = 0; i < u.size();) {
        if (es_letra(u[i])) {
            std::vector<uint32_t> w;
            std::string x;
            for (; i < u.size() && es_letra(u[i]); ++i) { w.push_back(a_minuscula(u[i])); a_utf8(x, w.back()); }
            std::string f = palabra_es(w, atonas.count(x) > 0);
            if (flojas.count(x)) for (size_t k; (k = f.find("ˈ")) != std::string::npos;) { f.replace(k, 2, "ˌ"); if (f.compare(k + 2, 2, "ɛ") == 0) f.replace(k + 2, 2, "e"); }
            if (f.empty()) continue;
            if (espacio && !r.empty()) r += ' ';
            espacio = true;
            r += f;
            continue;
        }
        const uint32_t c = u[i++];
        if (c == '.' || c == ',' || c == ';' || c == ':' || c == '!' || c == '?' || c == 0x2026) {
            if (r.empty()) continue;
            const char fin = r.back();
            if (std::string(".,;:!?").find(fin) == std::string::npos && !(r.size() >= 3 && r.compare(r.size() - 3, 3, "…") == 0)) a_utf8(r, c);
            else if ((c == '?' || c == '!') || (c == '.' && fin == ',')) { if (fin == ',' || fin == '.') r.pop_back(); if (r.back() != '?' && r.back() != '!') r += (char) c; }
            espacio = true;
        } else if (c == '(' || c == ')') {
            if (!r.empty() && std::string(".,;:!?").find(r.back()) == std::string::npos) r += ',';
            espacio = true;
        }
    }
    // Los sonidos que cambian con el de al lado, también de una palabra a otra: b, d y g suaves, y la n.
    std::vector<uint32_t> f = letras_de(r);
    const auto mudo = [](uint32_t c) { return c == ' ' || c == 0x2C8 || c == 0x2CC || c == 0x2D0; };
    const auto vecino = [&](size_t i, int d) -> uint32_t {
        for (long k = (long) i + d; k >= 0 && k < (long) f.size(); k += d) if (!mudo(f[(size_t) k])) return f[(size_t) k];
        return 0;
    };
    const auto pausa = [](uint32_t c) { return c == 0 || c == '.' || c == ',' || c == ';' || c == ':' || c == '!' || c == '?' || c == 0x2026; };
    const auto vocal = [](uint32_t c) { return c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u' || c == 0x25B || c == 'I' || c == 'A' || c == 'W' || c == 'j' || c == 'w'; };
    const std::vector<uint32_t> o = f;
    for (size_t i = 0; i < f.size(); ++i) {
        const uint32_t c = o[i];
        if (c == 'b' || c == 'd' || c == 0x261) {
            const uint32_t a = vecino(i, -1), s = vecino(i, 1);
            if (pausa(a) || a == 'n' || a == 'm' || a == 0x272 || a == 0x14B) continue;
            const bool ante = vocal(s) || s == 0x27E || s == 'l' || s == 'r';
            if (c == 'b' && (ante || ((s == 's' || s == 'x' || s == 't') && i + 1 < f.size() && f[i + 1] != ' '))) f[i] = 0x3B2;
            else if (c == 'd' && (ante || (s == 'x' && i + 1 < f.size() && f[i + 1] != ' '))) f[i] = 0xF0;
            else if (c == 0x261 && ante) f[i] = 0x263;
        } else if (c == 'n') {
            const uint32_t s = vecino(i, 1);
            if (s == 'b' || s == 'p' || s == 'f') f[i] = 'm';
            else if (s == 0x261 || s == 'x') f[i] = 0x14B;
        } else if (c == 0x29D && i > 0 && vecino(i, -1) == 'n') f[i] = 0x2A4;  // «un yate»
    }
    std::string s;
    for (uint32_t c : f) a_utf8(s, c);
    return s;
}

// Lo que hay que decir, en frases: la primera corta, para empezar a hablar cuanto antes.
inline std::vector<std::string> en_frases(const std::string & t, size_t max = 220) {
    std::vector<std::string> r;
    std::string a;
    for (size_t i = 0; i < t.size(); ++i) {
        a += t[i];
        const bool blanco = i + 1 >= t.size() || t[i + 1] == ' ' || t[i + 1] == '\n';
        const bool fin = blanco && (t[i] == '.' || t[i] == '!' || t[i] == '?' || t[i] == '\n' || (a.size() > max / 2 && (t[i] == ',' || t[i] == ';' || t[i] == ':')) || (a.size() > max && t[i + 1 < t.size() ? i + 1 : i] == ' '));
        if (!fin) continue;
        if (a.find_first_not_of(" \n\t.") != std::string::npos) r.push_back(a);
        a.clear();
    }
    if (a.find_first_not_of(" \n\t.") != std::string::npos) r.push_back(a);
    return r;
}

}  // namespace cece::voz
