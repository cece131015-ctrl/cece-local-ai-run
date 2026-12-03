// nucleo/src/tokenizador/tokenizador.cpp
#include "tokenizador.hpp"

#include "unicode.h"

using namespace cece_nucleo_unicode;

#include <algorithm>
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
    if (modelo != "gpt2") throw std::runtime_error("tokenizador '" + modelo + "' aún no soportado por el motor propio");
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
    pone_bos_ = g.entero("tokenizer.ggml.add_bos_token", 0) != 0 && bos_ >= 0;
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
        if (i > ini) bpe(texto.substr(ini, i - ini), sal);
        sal.push_back(hallado);
        i += tokens_[hallado].size();
        ini = i;
    }
    if (ini < texto.size()) bpe(texto.substr(ini), sal);
    return sal;
}

std::string Tokenizador::pieza(int32_t id, bool especiales) const {
    if (id < 0 || id >= (int32_t) tokens_.size()) return "";
    const std::string & t = tokens_[id];
    switch (tipos_[id]) {
        case CONTROL: return especiales ? t : "";
        case USUARIO: return t;
        case DESCONOCIDO:
        case SIN_USO: return "";
        default: break;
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
    for (int32_t i : ids) r += pieza(i, especiales);
    return r;
}

}  // namespace cece::nucleo
