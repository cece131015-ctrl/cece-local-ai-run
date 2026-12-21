// rag.hpp - 📚 consultar documentos locales (RAG) sin internet ni modelo de embeddings: los documentos se parten en
// trozos y se buscan con BM25 (el método clásico de los buscadores: cuenta qué palabras de la pregunta salen en cada
// trozo y lo raras que son).  Los trozos más parecidos se añaden a lo que lee el modelo.
//
// Lee texto, Markdown, código, CSV/JSON, HTML (sin etiquetas) y PDF (si está «pdftotext»).  El índice se guarda en
// <datos>/UserAndChats/documentos/indice.json.
#pragma once

#include "engram.hpp"
#include "util.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <mutex>
#include <set>
#include <unordered_map>

namespace cece {

struct TrozoDoc {
    std::string doc, texto;
    std::unordered_map<std::string, int> tf;
    int largo = 0;
};

class Rag {
  public:
    Rag() {
        try {
            cargar();
        } catch (const std::exception &) {  // un índice roto no impide arrancar (se rehace al añadir documentos)
            trozos_.clear();
            rutas_.clear();
        }
    }

    nlohmann::json json_estado() {
        std::lock_guard<std::mutex> l(mu_);
        nlohmann::json d = nlohmann::json::array();
        std::map<std::string, int> cuenta;
        for (const auto & t : trozos_) ++cuenta[t.doc];
        for (const auto & [doc, n] : cuenta) d.push_back({{"nombre", doc}, {"trozos", n}, {"ruta", rutas_.count(doc) ? rutas_[doc] : ""}});
        return {{"documentos", d}, {"trozos", trozos_.size()}, {"carpeta", ruta_txt(carpeta())}};
    }

    nlohmann::json indexar_carpeta(const std::string & dir_txt, std::string & err) {
        const fs::path dir = ruta(dir_txt);
        std::error_code ec;
        if (dir_txt.empty() || !fs::exists(dir, ec)) { err = "no existe: " + dir_txt; return {}; }
        int hechos = 0, saltados = 0;
        auto meter = [&](const fs::path & f) {
            std::string t;
            if (!texto_de_archivo(f, t)) { ++saltados; return; }
            anadir(ruta_txt(f.filename()) + " (" + ruta_txt(f.parent_path().filename()) + ")", ruta_txt(f), t);
            ++hechos;
        };
        if (fs::is_regular_file(dir, ec)) meter(dir);
        else {
            fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), fin;
            for (; !ec && it != fin && hechos < 3000; it.increment(ec)) {
                const std::string n = ruta_txt(it->path().filename());
                if (!n.empty() && n[0] == '.') { if (it->is_directory()) it.disable_recursion_pending(); continue; }
                if (n == "node_modules" || n == "target" || n == "build" || n == "__pycache__") { it.disable_recursion_pending(); continue; }
                std::error_code e2;
                if (it->is_regular_file(e2) && it->file_size(e2) < 8 * 1024 * 1024) meter(it->path());
            }
        }
        guardar();
        return {{"ok", true}, {"leidos", hechos}, {"saltados", saltados}, {"trozos", trozos_.size()}};
    }

    nlohmann::json anadir_texto(const std::string & nombre, const std::string & texto, std::string & err) {
        if (recortar(nombre).empty() || recortar(texto).empty()) { err = "falta el nombre o el texto"; return {}; }
        anadir(nombre, "", texto);
        guardar();
        return {{"ok", true}, {"trozos", trozos_.size()}};
    }

    nlohmann::json quitar(const std::string & doc) {
        std::lock_guard<std::mutex> l(mu_);
        const size_t antes = trozos_.size();
        trozos_.erase(std::remove_if(trozos_.begin(), trozos_.end(), [&](const TrozoDoc & t) { return t.doc == doc; }), trozos_.end());
        rutas_.erase(doc);
        rehacer_df();
        guardar_sin_bloqueo();
        return {{"ok", antes != trozos_.size()}};
    }

    std::vector<std::pair<double, size_t>> buscar(const std::string & q, int k) {
        std::lock_guard<std::mutex> l(mu_);
        std::vector<std::pair<double, size_t>> r;
        if (trozos_.empty()) return r;
        const auto terminos = palabras(q);
        const double N = (double) trozos_.size(), media = largo_medio_ > 0 ? largo_medio_ : 1;
        constexpr double k1 = 1.2, b = 0.75;
        for (size_t i = 0; i < trozos_.size(); ++i) {
            const auto & t = trozos_[i];
            double s = 0;
            for (const auto & w : terminos) {
                auto it = t.tf.find(w);
                if (it == t.tf.end()) continue;
                const double df = df_.count(w) ? df_[w] : 0;
                const double idf = std::log(1.0 + (N - df + 0.5) / (df + 0.5));
                const double f = it->second;
                s += idf * f * (k1 + 1) / (f + k1 * (1 - b + b * t.largo / media));
            }
            if (s > 0) r.push_back({s, i});
        }
        std::sort(r.begin(), r.end(), [](auto & a, auto & c) { return a.first > c.first; });
        if ((int) r.size() > k) r.resize((size_t) k);
        return r;
    }

    nlohmann::json buscar_json(const std::string & q, int k) {
        auto r = buscar(q, k);
        std::lock_guard<std::mutex> l(mu_);
        nlohmann::json a = nlohmann::json::array();
        for (const auto & [s, i] : r) a.push_back({{"doc", trozos_[i].doc}, {"puntos", std::round(s * 100) / 100}, {"texto", trozos_[i].texto}});
        return a;
    }

    // Lo que se añade a las instrucciones del modelo (vacío si no hay nada parecido).
    std::string contexto(const std::string & q, int k) {
        auto r = buscar(q, k);
        if (r.empty()) return "";
        std::lock_guard<std::mutex> l(mu_);
        std::string s = "# Documentos locales\nFragmentos de los documentos del usuario relacionados con la pregunta (cítalos por su número si los usas):\n";
        int n = 0;
        for (const auto & [p, i] : r) s += "\n[" + std::to_string(++n) + "] " + trozos_[i].doc + ":\n" + trozos_[i].texto + "\n";
        return s;
    }

  private:
    std::mutex mu_;
    std::vector<TrozoDoc> trozos_;
    std::unordered_map<std::string, int> df_;
    std::map<std::string, std::string> rutas_;
    double largo_medio_ = 0;

    static fs::path carpeta() { return carpeta_usuario() / "documentos"; }

    // minúsculas y sin tildes (para que «canción» y «cancion» sean lo mismo)
    static std::vector<std::string> palabras(const std::string & s) {
        static const std::set<std::string> vacias = {"el", "la", "los", "las", "un", "una", "unos", "unas", "de", "del", "al", "en", "y", "o",
                                                     "que", "es", "se", "por", "para", "con", "no", "su", "sus", "lo", "le", "como", "mas",
                                                     "pero", "sin", "sobre", "the", "a", "an", "of", "to", "in", "and", "or", "is", "are", "for",
                                                     "on", "with", "as", "by", "it", "this", "that", "be", "at", "from"};
        std::vector<std::string> r;
        std::string w;
        auto cerrar = [&]() {
            if (w.size() >= 2 && !vacias.count(w)) r.push_back(w);
            w.clear();
        };
        for (size_t i = 0; i < s.size(); ++i) {
            const unsigned char c = (unsigned char) s[i];
            if (c < 0x80) {
                if (std::isalnum(c)) w += (char) std::tolower(c);
                else cerrar();
                continue;
            }
            // UTF-8 de dos bytes: las letras con tilde del español y similares, sin tilde
            if (c == 0xC3 && i + 1 < s.size()) {
                const unsigned char d = (unsigned char) s[++i];
                static const char * mapa = "aaaaaaaceeeeiiiidnooooo/ouuuuyty";  // 0xA0..0xBF (minúsculas); 0x80..0x9F, mayúsculas
                const int k = d >= 0xA0 ? d - 0xA0 : d >= 0x80 ? d - 0x80 : -1;
                if (k >= 0 && k < 32 && mapa[k] != '/') w += mapa[k];
                else cerrar();
                continue;
            }
            // otros alfabetos: se guardan tal cual (cada carácter de varios bytes)
            int n = (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
            w += s.substr(i, (size_t) n);
            i += (size_t) n - 1;
        }
        cerrar();
        return r;
    }

    static bool texto_de_archivo(const fs::path & f, std::string & t) {
        std::string ext = minus(ruta_txt(f.extension()));
        static const std::set<std::string> texto = {".txt", ".md", ".markdown", ".rst", ".csv", ".tsv", ".json", ".jsonl", ".yaml", ".yml",
                                                    ".toml", ".ini", ".cfg", ".xml", ".tex", ".log", ".py", ".js", ".ts", ".tsx", ".jsx",
                                                    ".c", ".cc", ".cpp", ".h", ".hpp", ".cs", ".java", ".kt", ".go", ".rs", ".rb", ".php",
                                                    ".pl", ".lua", ".sh", ".ps1", ".bat", ".sql", ".r", ".jl", ".swift", ".dart", ".m",
                                                    ".scala", ".vue", ".svelte", ".css", ".scss", ".org", ".adoc"};
        if (ext == ".pdf") {
#if defined(_WIN32)
            const std::string orden = "\"pdftotext -layout -q \"" + ruta_txt(f) + "\" - 2>NUL\"";
#else
            std::string q = "'";
            for (char c : ruta_txt(f)) q += c == '\'' ? std::string("'\\''") : std::string(1, c);
            q += "'";
            const std::string orden = "pdftotext -layout -q " + q + " - 2>/dev/null";
#endif
            FILE * p = abrir_proceso(orden, "r");
            if (!p) return false;
            char b[8192];
            size_t n;
            while ((n = std::fread(b, 1, sizeof b, p)) > 0) t.append(b, n);
            cerrar_proceso(p);
            return !recortar(t).empty();
        }
        if (ext == ".html" || ext == ".htm") {
            std::string h;
            if (!leer_archivo(f, h)) return false;
            bool dentro = false;
            for (char c : h) {
                if (c == '<') dentro = true;
                else if (c == '>') { dentro = false; t += ' '; }
                else if (!dentro) t += c;
            }
            return !recortar(t).empty();
        }
        if (!texto.count(ext)) return false;
        if (!leer_archivo(f, t)) return false;
        return t.find('\0') == std::string::npos && !recortar(t).empty();
    }

    // Trozos de ~900 letras que se solapan un poco, cortando por párrafos o líneas cuando se puede.
    void anadir(const std::string & doc, const std::string & ruta_doc, const std::string & texto) {
        Engram::global().aprender(texto, 64);  // 📖 tus documentos, también al diccionario Engram
        std::lock_guard<std::mutex> l(mu_);
        trozos_.erase(std::remove_if(trozos_.begin(), trozos_.end(), [&](const TrozoDoc & t) { return t.doc == doc; }), trozos_.end());
        if (!ruta_doc.empty()) rutas_[doc] = ruta_doc;
        constexpr size_t kLargo = 900, kSolape = 150;
        size_t i = 0;
        while (i < texto.size()) {
            size_t fin = std::min(texto.size(), i + kLargo);
            if (fin < texto.size()) {
                size_t c = texto.rfind("\n\n", fin);
                if (c == std::string::npos || c <= i + kLargo / 2) c = texto.rfind('\n', fin);
                if (c == std::string::npos || c <= i + kLargo / 2) c = texto.rfind(". ", fin);
                if (c != std::string::npos && c > i + kLargo / 2) fin = c + 1;
            }
            while (fin < texto.size() && ((unsigned char) texto[fin] & 0xC0) == 0x80) ++fin;
            TrozoDoc t;
            t.doc = doc;
            t.texto = recortar(texto.substr(i, fin - i));
            if (!t.texto.empty()) {
                for (const auto & w : palabras(doc + " " + t.texto)) ++t.tf[w];
                for (const auto & [w, n] : t.tf) t.largo += n;
                trozos_.push_back(std::move(t));
            }
            if (fin >= texto.size()) break;
            size_t sig = fin > kSolape ? fin - kSolape : fin;
            while (sig < texto.size() && ((unsigned char) texto[sig] & 0xC0) == 0x80) ++sig;
            i = std::max(sig, i + 1);
        }
        rehacer_df();
    }

    void rehacer_df() {
        df_.clear();
        double total = 0;
        for (const auto & t : trozos_) {
            for (const auto & [w, n] : t.tf) ++df_[w];
            total += t.largo;
        }
        largo_medio_ = trozos_.empty() ? 0 : total / (double) trozos_.size();
    }

    void cargar() {
        std::string t;
        if (!leer_archivo(carpeta() / "indice.json", t)) return;
        auto j = nlohmann::json::parse(t, nullptr, false);
        if (!j.is_object()) return;
        for (const auto & x : j.value("trozos", nlohmann::json::array())) {
            TrozoDoc d;
            d.doc = x.value("doc", "");
            d.texto = x.value("texto", "");
            for (const auto & w : palabras(d.doc + " " + d.texto)) ++d.tf[w];
            for (const auto & [w, n] : d.tf) d.largo += n;
            trozos_.push_back(std::move(d));
        }
        const nlohmann::json rutas = j.value("rutas", nlohmann::json::object());
        if (rutas.is_object())
            for (auto it = rutas.begin(); it != rutas.end(); ++it)
                if (it.value().is_string()) rutas_[it.key()] = it.value();
        rehacer_df();
    }

    void guardar() {
        std::lock_guard<std::mutex> l(mu_);
        guardar_sin_bloqueo();
    }
    void guardar_sin_bloqueo() {
        nlohmann::json j;
        j["trozos"] = nlohmann::json::array();
        for (const auto & t : trozos_) j["trozos"].push_back({{"doc", t.doc}, {"texto", t.texto}});
        j["rutas"] = rutas_;
        std::error_code ec;
        fs::create_directories(carpeta(), ec);
        escribir_archivo(carpeta() / "indice.json", j.dump(1, ' ', false, nlohmann::json::error_handler_t::replace));
    }
};

}  // namespace cece
