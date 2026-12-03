// nucleo/src/tokenizador/tokenizador.hpp - tokenizador propio: BPE byte-level (GPT-2/Qwen/DeepSeek/Kimi/Llama 3)
// y SentencePiece (Llama 1/2, Mistral 7B, Mixtral...: espacios como "▁", uniones por puntuación, bytes <0xXX>).
//
// El troceado previo (expresiones regulares Unicode) usa unicode.cpp copiado de llama.cpp (MIT).  El resto
// (tokens especiales, uniones BPE, bytes sueltos, texto de vuelta) es propio y sigue el comportamiento de
// llama-vocab.cpp para dar los mismos tokens.
#pragma once

#include "../core/gguf.hpp"

#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace cece::nucleo {

class Tokenizador {
  public:
    explicit Tokenizador(const Gguf & g);

    // especiales=true: "<|im_start|>" y similares en el texto se convierten en su token.
    std::vector<int32_t> tokenizar(const std::string & texto, bool especiales = true, bool con_bos = true) const;
    // Texto de un token (los de control solo si `especiales`).
    std::string pieza(int32_t id, bool especiales = false) const;
    std::string texto(const std::vector<int32_t> & ids, bool especiales = false) const;

    bool es_fin(int32_t id) const { return fin_.count(id) != 0; }
    int32_t id(const std::string & texto) const {
        auto it = a_id_.find(texto);
        return it == a_id_.end() ? -1 : it->second;
    }
    int32_t bos() const { return bos_; }
    bool pone_bos() const { return pone_bos_; }
    int n_vocab() const { return (int) tokens_.size(); }
    const std::string & pre() const { return pre_; }
    const std::string & plantilla() const { return plantilla_; }

  private:
    std::vector<std::string> tokens_;
    std::vector<int> tipos_;
    std::unordered_map<std::string, int32_t> a_id_;
    std::unordered_map<std::string, int> rangos_;  // "izq der" -> orden de la unión
    std::vector<std::string> regex_;
    std::vector<int32_t> especiales_;  // ordenados de más largo a más corto
    std::set<int32_t> fin_;
    int32_t bos_ = -1;
    bool pone_bos_ = false, ignorar_uniones_ = false;
    // SentencePiece
    bool spm_ = false, espacio_delante_ = true, solo_primero_ = false;
    std::vector<float> puntos_;
    int32_t bytes_[256];
    void spm(const std::string & texto, std::vector<int32_t> & sal) const;
    std::string pre_, plantilla_;

    void bpe(const std::string & trozo, std::vector<int32_t> & sal) const;
};

}  // namespace cece::nucleo
