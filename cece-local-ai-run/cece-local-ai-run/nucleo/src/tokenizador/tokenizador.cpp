// nucleo/src/tokenizador/tokenizador.cpp
#include "tokenizador.hpp"

#include "unicode.h"

using namespace cece_nucleo_unicode;

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <queue>
#include <stdexcept>

namespace cece::nucleo {

namespace {
enum { NORMAL = 1, DESCONOCIDO = 2, CONTROL = 3, USUARIO = 4, SIN_USO = 5, BYTE = 6 };

const char * kQwen2 =
    "(?:'[sS]|'[tT]|'[rR][eE]|'[vV][eE]|'[mM]|'[lL][lL]|'[dD])|[^\\r\\n\\p{L}\\p{N}]?\\p{L}+|\\p{N}| ?[^\\s\\p{L}\\p{N}]+[\\r\\n]*|\\s*[\\r\\n]+|\\s+(?!\\S)|\\s+";
const char * kQwen35 =
    "(?:'[sS]|'[tT]|'[rR][eE]|'[vV][eE]|'[mM]|'[lL][lL]|'[dD])|[^\\r\\n\\p{L}\\p{N}]?[\\p{L}\\p{M}]+|\\p{N}| ?[^\\s\\p{L}\\p{M}\\p{N}]+[\\r\\n]*|\\s*[\\r\\n]+|\\s+(?!\\S)|\\s+";
const char * kLlama3 =
    "(?:'[sS]|'[tT]|'[rR][eE]|'[vV][eE]|'[mM]|'[lL][lL]|'[dD])|[^\\r\\n\\p{L}\\p{N}]?\\p{L}+|\\p{N}{1,3}| ?[^\\s\\p{L}\\p{N}]+[\\r\\n]*|\\s*[\\r\\n]+|\\s+(?!\\S)|\\s+";
const char * kGpt2 = "'s|'t|'re|'ve|'m|'ll|'d| ?\\p{L}+| ?\\p{N}+| ?[^\\s\\p{L}\\p{N}]+|\\s+(?!\\S)";

struct Simbolo {
    int prev, next;
    size_t ini, n;
};
struct Par {
    int izq, der, rango;
    size_t tam;
    bool operator<(const Par & o) const { return rango > o.rango || (rango == o.rango && izq > o.izq); }
};
}  // namespace

Tokenizador::Tokenizador(const Gguf & g) {
    const std::string modelo = g.texto("tokenizer.ggml.model");
    if (modelo != "gpt2" && modelo != "llama")
        throw std::runtime_error("tokenizador '" + modelo + "' aún no soportado por el motor propio");
    spm_ = modelo == "llama";
    pre_ = g.texto("tokenizer.ggml.pre", "default");
    plantilla_ = g.texto("tokenizer.chat_template");
    const Valor * t = g.clave("tokenizer.ggml.tokens");
    if (!t) throw std::runtime_error("el GGUF no trae vocabulario");
    tokens_.reserve(t->lista.size());
    for (const auto & v : t->lista) tokens_.push_back(v.s);
    tipos_.assign(tokens_.size(), NORMAL);
    if (const Valor * ty = g.clave("tokenizer.ggml.token_type"))
        for (size_t i = 0; i < ty->lista.size() && i < tipos_.size(); ++i) tipos_[i] = (int) ty->lista[i].entero(NORMAL);
    for (size_t i = 0; i < tokens_.size(); ++i) a_id_.emplace(tokens_[i], (int32_t) i);
    if (const Valor * m = g.clave("tokenizer.ggml.merges"))
        for (size_t i = 0; i < m->lista.size(); ++i) rangos_.emplace(m->lista[i].s, (int) i);

    if (pre_ == "qwen2" || pre_ == "deepseek-r1-qwen") regex_ = {kQwen2};
    else if (pre_ == "qwen35") regex_ = {kQwen35};
    else if (pre_ == "deepseek-v3")
        regex_ = {"\\p{N}{1,3}", "[一-龥぀-ゟ゠-ヿ]+",
                  "[!\"#$%&'()*+,\\-./:;<=>?@\\[\\\\\\]^_`{|}~][A-Za-z]+|[^\r\n\\p{L}\\p{P}\\p{S}]?[\\p{L}\\p{M}]+| ?[\\p{P}\\p{S}]+[\r\n]*|\\s*[\r\n]+|\\s+(?!\\S)|\\s+"};
    else if (pre_ == "kimi-k2") regex_ = {"\\p{Han}+"};  // activa el troceado especial de K2 en unicode.cpp
    else if (pre_ == "llama3" || pre_ == "llama-bpe") {
        regex_ = {kLlama3};
        ignorar_uniones_ = true;
    }
    else regex_ = {kGpt2};

    // Tokens especiales que se buscan en el texto (control y definidos por el usuario).
    for (size_t i = 0; i < tokens_.size(); ++i)
        if ((tipos_[i] == CONTROL || tipos_[i] == USUARIO) && !tokens_[i].empty()) especiales_.push_back((int32_t) i);
    std::stable_sort(especiales_.begin(), especiales_.end(),
                     [&](int32_t a, int32_t b) { return tokens_[a].size() > tokens_[b].size(); });

    bos_ = (int32_t) g.entero("tokenizer.ggml.bos_token_id", -1);
    pone_bos_ = g.entero("tokenizer.ggml.add_bos_token", spm_ ? 1 : 0) != 0 && bos_ >= 0;
    if (spm_) {
        // SentencePiece (como llm_tokenizer_spm de llama.cpp): puntuaciones, espacio delante, bytes <0xXX>.
        if (const Valor * v = g.clave("tokenizer.ggml.scores"))
            for (const auto & x : v->lista) puntos_.push_back((float) x.real(0));
        puntos_.resize(tokens_.size(), 0.0f);
        espacio_delante_ = g.entero("tokenizer.ggml.add_space_prefix", 1) != 0;
        solo_primero_ = g.texto("tokenizer.ggml.metaspace.prepend_scheme") == "first";
        for (int b = 0; b < 256; ++b) {
            char nombre[8];
            std::snprintf(nombre, sizeof nombre, "<0x%02X>", b);
            bytes_[b] = id(nombre);
        }
    }
    // Fin de turno: los ids del GGUF más los textos conocidos (como hace llama.cpp).
    for (const char * k : {"tokenizer.ggml.eos_token_id", "tokenizer.ggml.eot_token_id", "tokenizer.ggml.eom_token_id"}) {
        const int64_t v = g.entero(k, -1);
        if (v >= 0 && v < (int64_t) tokens_.size()) fin_.insert((int32_t) v);
    }
    for (const char * s : {"<|im_end|>", "<|endoftext|>", "<|eot_id|>", "<|eom_id|>", "<｜end▁of▁sentence｜>", "<|end|>",
                           "<end_of_turn>", "[EOS]", "<|im_end|>", "<|end_of_text|>"}) {
        const int32_t i = id(s);
        if (i >= 0 && (tipos_[i] == CONTROL || tipos_[i] == USUARIO)) fin_.insert(i);
    }
}

// SentencePiece: se unen pares de piezas mientras la unión sea un token, la de más puntuación primero.
void Tokenizador::spm(const std::string & texto, std::vector<int32_t> & sal) const {
    struct Sim {
        int prev, next;
        size_t ini, n;
    };
    struct Par {
        int izq, der;
        float punt;
        size_t tam;
        bool operator<(const Par & o) const { return punt < o.punt || (punt == o.punt && izq > o.izq); }
    };
    std::vector<Sim> s;
    for (size_t off = 0; off < texto.size();) {
        const size_t n = std::min(texto.size() - off, (size_t) unicode_len_utf8(texto[off]));
        s.push_back({(int) s.size() - 1, off + n == texto.size() ? -1 : (int) s.size() + 1, off, n});
        off += n;
    }
    if (s.empty()) return;
    std::priority_queue<Par> cola;
    std::map<std::string, std::pair<int, int>> deshacer;
    auto nuevo = [&](int a, int b) {
        if (a < 0 || b < 0) return;
        const std::string t = texto.substr(s[a].ini, s[a].n + s[b].n);
        auto it = a_id_.find(t);
        if (it == a_id_.end()) return;
        cola.push({a, b, puntos_[it->second], t.size()});
        deshacer[t] = {a, b};
    };
    for (int i = 1; i < (int) s.size(); ++i) nuevo(i - 1, i);
    while (!cola.empty()) {
        const Par p = cola.top();
        cola.pop();
        Sim & a = s[p.izq];
        Sim & b = s[p.der];
        if (a.n == 0 || b.n == 0 || a.n + b.n != p.tam) continue;
        a.n += b.n;
        b.n = 0;
        a.next = b.next;
        if (b.next >= 0) s[b.next].prev = p.izq;
        nuevo(a.prev, p.izq);
        nuevo(p.izq, a.next);
    }
    for (int i = 0; i != -1; i = s[i].next) {
        // Si la pieza no es un token, se deshace en sus dos mitades (o en bytes, si tampoco).
        std::vector<std::pair<size_t, size_t>> pendientes = {{s[i].ini, s[i].n}};
        while (!pendientes.empty()) {
            const auto [ini, n] = pendientes.back();
            pendientes.pop_back();
            const std::string t = texto.substr(ini, n);
            auto it = a_id_.find(t);
            if (it != a_id_.end()) {
                sal.push_back(it->second);
                continue;
            }
            auto d = deshacer.find(t);
            if (d == deshacer.end()) {
                for (char c : t)
                    if (bytes_[(unsigned char) c] >= 0) sal.push_back(bytes_[(unsigned char) c]);
                continue;
            }
            const Sim & izq = s[d->second.first];
            const size_t n_izq = s[d->second.second].ini - izq.ini;
            pendientes.push_back({ini + n_izq, n - n_izq});
            pendientes.push_back({ini, n_izq});
        }
    }
}

void Tokenizador::bpe(const std::string & texto, std::vector<int32_t> & sal) const {
    for (const std::string & w : unicode_regex_split(texto, regex_, true)) {
        if (ignorar_uniones_) {
            auto it = a_id_.find(w);
            if (it != a_id_.end()) {
                sal.push_back(it->second);
                continue;
            }
        }
        std::vector<Simbolo> s;
        for (size_t off = 0; off < w.size();) {
            const size_t n = std::min(w.size() - off, (size_t) unicode_len_utf8(w[off]));
            s.push_back({(int) s.size() - 1, off + n == w.size() ? -1 : (int) s.size() + 1, off, n});
            off += n;
        }
        std::priority_queue<Par> cola;
        auto nuevo = [&](int a, int b) {
            if (a < 0 || b < 0) return;
            auto it = rangos_.find(w.substr(s[a].ini, s[a].n) + " " + w.substr(s[b].ini, s[b].n));
            if (it == rangos_.end()) return;
            cola.push({a, b, it->second, s[a].n + s[b].n});
        };
        for (int i = 1; i < (int) s.size(); ++i) nuevo(i - 1, i);
        while (!cola.empty()) {
            const Par p = cola.top();
            cola.pop();
            Simbolo & a = s[p.izq];
            Simbolo & b = s[p.der];
            if (a.n == 0 || b.n == 0 || a.n + b.n != p.tam) continue;
            a.n += b.n;
            b.n = 0;
            a.next = b.next;
            if (b.next >= 0) s[b.next].prev = p.izq;
            nuevo(a.prev, p.izq);
            nuevo(p.izq, a.next);
        }
        for (const Simbolo & x : s) {
            if (x.n == 0) continue;
            const std::string pz = w.substr(x.ini, x.n);
            auto it = a_id_.find(pz);
            if (it != a_id_.end()) {
                sal.push_back(it->second);
                continue;
            }
            for (char c : pz) {  // sin token: byte a byte
                auto b = a_id_.find(std::string(1, c));
                if (b != a_id_.end()) sal.push_back(b->second);
            }
        }
    }
}

std::vector<int32_t> Tokenizador::tokenizar(const std::string & texto, bool especiales, bool con_bos) const {
    std::vector<int32_t> sal;
    if (pone_bos_ && con_bos) sal.push_back(bos_);
    bool espacio = espacio_delante_;
    auto trozo = [&](const std::string & t) {
        if (!spm_) {
            bpe(t, sal);
            return;
        }
        std::string e;  // los espacios se escriben "▁"
        for (char c : t) {
            if (c == ' ') e += "\xE2\x96\x81";
            else e += c;
        }
        if (espacio && (!solo_primero_ || e.rfind("\xE2\x96\x81", 0) != 0)) e.insert(0, "\xE2\x96\x81");
        spm(e, sal);
        espacio = false;
    };
    size_t i = 0, ini = 0;
    while (i < texto.size()) {
        int32_t hallado = -1;
        for (int32_t e : especiales_) {
            if (!especiales && tipos_[e] == CONTROL) continue;
            const std::string & s = tokens_[e];
            if (texto.compare(i, s.size(), s) == 0) {
                hallado = e;
                break;
            }
        }
        if (hallado < 0) {
            ++i;
            continue;
        }
        if (i > ini) trozo(texto.substr(ini, i - ini));
        sal.push_back(hallado);
        espacio = espacio_delante_ && !solo_primero_;
        i += tokens_[hallado].size();
        ini = i;
    }
    if (ini < texto.size()) trozo(texto.substr(ini));
    return sal;
}

std::string Tokenizador::pieza(int32_t id, bool especiales) const {
    if (id < 0 || id >= (int32_t) tokens_.size()) return "";
    const std::string & t = tokens_[id];
    switch (tipos_[id]) {
        case CONTROL: return especiales ? t : "";
        case USUARIO: return t;
        case DESCONOCIDO: return especiales ? t : "";
        case SIN_USO: return "";
        case BYTE:
            if (spm_ && t.size() == 6) return std::string(1, (char) std::strtol(t.substr(3, 2).c_str(), nullptr, 16));
            break;
        default: break;
    }
    if (spm_) {  // "▁" vuelve a ser espacio
        std::string r;
        for (size_t i = 0; i < t.size(); ++i) {
            if (t.compare(i, 3, "\xE2\x96\x81") == 0) {
                r += ' ';
                i += 2;
            } else {
                r += t[i];
            }
        }
        return r;
    }
    // byte-level: cada carácter del token representa un byte
    std::string r;
    for (uint32_t cp : unicode_cpts_from_utf8(t)) {
        try {
            r.push_back((char) unicode_cpt_to_byte(cp));
        } catch (...) {
            r += unicode_cpt_to_utf8(cp);
        }
    }
    return r;
}

std::string Tokenizador::texto(const std::vector<int32_t> & ids, bool especiales) const {
    std::string r;
    bool primero = true;
    for (int32_t i : ids) {
        if (i == bos_ && pone_bos_ && primero && !especiales) continue;
        std::string p = pieza(i, especiales);
        // SentencePiece: el espacio que se puso delante al tokenizar se quita, una vez (como llama_detokenize).
        if (primero && spm_ && espacio_delante_ && !p.empty() && p[0] == ' ') p.erase(0, 1);
        primero = false;
        r += p;
    }
    return r;
}

}  // namespace cece::nucleo
