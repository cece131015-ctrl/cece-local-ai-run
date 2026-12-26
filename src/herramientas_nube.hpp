// herramientas_nube.hpp - 🧰 las herramientas, como las pide cada IA por API (function calling).
//
// Un modelo de este equipo las lee en sus instrucciones (api_ia.hpp).  Los de las empresas están entrenados para recibirlas aparte, en
// su petición, y responden con llamadas aparte: contadas en el texto, unos escriben la llamada mal y otros (gpt-oss en Groq) intentan
// la suya y la empresa contesta con un error.  Aquí se eligen las que van (a la medida del plan) y la conversación, que se guarda en
// texto (<tool_call>, <tool_response>), se pasa a la forma de cada una.  Si un modelo no las admite, van en el texto, como antes.
#pragma once

#include "api_ia.hpp"

#include <deque>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace cece {

struct HerramientasNube {
    std::vector<HerramientaAPI> hs;  // las que van, ya a la medida
    std::string en_texto;            // lo mismo en las instrucciones, para el modelo que no las admita
    size_t letras = 0;               // lo que ocupan
};
inline thread_local const HerramientasNube * g_herramientas_nube = nullptr;  // las de la petición en curso

// El nombre con el que se manda: las empresas solo admiten letras, números, «_» y «-», y 64 como mucho (los de los MCP a veces pasan).
inline std::string nombre_api(const std::string & n) {
    std::string r;
    for (const char c : n) r += std::isalnum((unsigned char) c) || c == '_' || c == '-' ? c : '_';
    if (r == n && r.size() <= 64) return r;
    uint32_t h = 2166136261u;
    for (const unsigned char c : n) h = (h ^ c) * 16777619u;
    char cola[12];
    std::snprintf(cola, sizeof cola, "_%08x", h);
    return r.substr(0, 55) + cola;
}

// El esquema de los argumentos, sin lo que sobra.  `breve`: sin las explicaciones de cada uno.
inline jsonv esquema_limpio(const jsonv & p, bool breve) {
    jsonv r = p.is_object() ? p : jsonv::object();
    for (const char * k : {"$schema", "$id", "title"}) r.erase(k);
    if (!r.contains("type")) r["type"] = "object";
    if (r["type"] == "object" && (!r.contains("properties") || !r["properties"].is_object())) r["properties"] = jsonv::object();
    if (breve && r.contains("properties") && r["properties"].is_object())
        for (auto & [k, v] : r["properties"].items()) {
            if (!v.is_object()) continue;
            v.erase("description");
            v.erase("title");
            v.erase("examples");
            if (v.contains("items") && v["items"].is_object() && v["items"].contains("properties")) v["items"] = esquema_limpio(v["items"], true);
        }
    return r;
}
inline size_t letras_de(const HerramientaAPI & h) { return h.nombre.size() + h.descripcion.size() + h.parametros.dump().size() + 40; }

// Las que van en la petición, sin pasar de `max_letras`: enteras; resumidas; sin las de los plugins; y, si aún no caben, las más útiles.
// Las que se quedan fuera se nombran en «mas_herramientas»: al pedirlas, van desde el paso siguiente (`pedidas`).
inline std::vector<HerramientaAPI> herramientas_a_medida(const std::vector<HerramientaAPI> & hs, size_t max_letras, const std::set<std::string> & pedidas = {}) {
    const auto resumir = [&](const HerramientaAPI & h, size_t frase) {
        HerramientaAPI x = h;
        if (frase > 0) {
            x.descripcion = h.corta.empty() ? primera_frase(h.descripcion, frase) : cortar(h.corta, frase * 2);
            x.parametros = esquema_limpio(h.parametros, true);
        } else x.parametros = esquema_limpio(h.parametros, false);
        if (max_letras < 900000) x.descripcion = cortar(x.descripcion, 1000);  // (OpenAI no admite más de 1024; las de otro programa van como él las manda)
        return x;
    };
    const auto de_plugin = [](const HerramientaAPI & h) { return empieza(h.nombre, "plugin_"); };
    for (const size_t frase : {(size_t) 0, (size_t) 200, (size_t) 90}) {
        std::vector<HerramientaAPI> v;
        size_t s = 0;
        for (const auto & h : hs) { v.push_back(resumir(h, frase)); s += letras_de(v.back()); }
        if (s <= max_letras && v.size() <= 100) return v;  // (128 es lo más que admiten)
    }
    // Por orden: las que ha pedido, las de trabajar en la carpeta e internet, las demás del programa y, al final, las de los plugins.
    static const std::vector<const char *> primero = {"leer_archivo", "escribir_archivo", "editar_archivo", "listar_archivos", "ejecutar_codigo", "terminal", "buscar_web", "leer_web", "navegador",
                                                      "buscar_en_archivos", "mini_agentes", "delegar", "tareas"};
    std::vector<const HerramientaAPI *> orden;
    const auto poner = [&](const HerramientaAPI & h) { if (std::find(orden.begin(), orden.end(), &h) == orden.end()) orden.push_back(&h); };
    for (const auto & h : hs) if (pedidas.count(h.nombre)) poner(h);
    for (const char * n : primero) for (const auto & h : hs) if (h.nombre == n) poner(h);
    for (const auto & h : hs) if (!de_plugin(h)) poner(h);
    for (const auto & h : hs) poner(h);
    std::vector<HerramientaAPI> v;
    size_t s = 0;
    std::string fuera;
    for (const HerramientaAPI * h : orden) {
        HerramientaAPI x = resumir(*h, 90);
        const size_t l = letras_de(x);
        if (v.size() < 100 && (pedidas.count(h->nombre) || (!de_plugin(*h) && s + l + 500 <= std::max<size_t>(max_letras, 1500)))) { s += l; v.push_back(std::move(x)); }
        else fuera += (fuera.empty() ? "" : ", ") + h->nombre;
    }
    if (!fuera.empty()) {
        HerramientaAPI m;
        m.nombre = kMasHerramientas;
        m.descripcion = "Brings more tools, to use them from your next step (several names separated by commas). There are: " + cortar(fuera, std::max<size_t>(400, max_letras / 5));
        m.parametros = {{"type", "object"}, {"properties", {{"nombres", {{"type", "string"}}}}}, {"required", {"nombres"}}};
        v.push_back(m);
    }
    return v;
}

// ------------------------------------------------------------------ la conversación
// Los resultados que trae un mensaje, por orden; en `resto`, lo que dice además.
inline std::vector<std::string> sacar_resultados(const std::string & texto, std::string & resto) {
    static const std::string ini = "<tool_response>", fin = "</tool_response>";
    std::vector<std::string> v;
    resto.clear();
    size_t i = 0;
    while (true) {
        const size_t a = texto.find(ini, i);
        if (a == std::string::npos) { resto += texto.substr(i); break; }
        resto += texto.substr(i, a - i);
        const size_t b = texto.find(fin, a);
        v.push_back(recortar(texto.substr(a + ini.size(), b == std::string::npos ? std::string::npos : b - a - ini.size())));
        if (b == std::string::npos) break;
        i = b + fin.size();
    }
    resto = recortar(resto);
    return v;
}

// Un paso con herramientas: lo que dijo, las que llamó y lo que contestó cada una (`resultados`, tantos como llamadas).
struct PasoHerramientas {
    std::string dicho, detras;  // `detras`: lo que decía además el mensaje de los resultados
    std::vector<LlamadaAPI> llamadas;
    std::vector<std::string> resultados;
};
inline bool paso_con_herramientas(const std::string & ia, const std::string & usuario, PasoHerramientas & p) {
    p = PasoHerramientas{};
    if (!contiene(ia, "<tool_call>") || !contiene(usuario, "<tool_response>")) return false;
    p.llamadas = extraer_llamadas(ia, p.dicho, {});
    if (p.llamadas.empty()) return false;
    p.resultados = sacar_resultados(usuario, p.detras);
    if (p.resultados.size() > p.llamadas.size()) {  // (no casan: que no se pierda nada)
        for (size_t i = p.llamadas.size(); i < p.resultados.size(); ++i) p.resultados[p.llamadas.size() - 1] += "\n\n" + p.resultados[i];
        p.resultados.resize(p.llamadas.size());
    }
    while (p.resultados.size() < p.llamadas.size()) p.resultados.push_back("(not done)");
    for (auto & r : p.resultados) if (r.empty()) r = "(nothing)";
    return true;
}
// El nombre de cada llamada en la petición: nueve letras o números, que es lo que admiten todas (Mistral no quiere otra cosa).
inline std::string id_de_llamada(int n) {
    std::string s = std::to_string(n);
    return "c" + std::string(s.size() < 8 ? 8 - s.size() : 0, '0') + s;
}

// Una llamada que llegó aparte, en el texto en que se guarda.
inline std::string llamada_a_texto(std::string nombre, const std::string & args, const HerramientasNube * hn = nullptr) {
    if (empieza(nombre, "functions.")) nombre = nombre.substr(10);
    if (const size_t k = nombre.find("<|"); k != std::string::npos) nombre = nombre.substr(0, k);  // (gpt-oss, a veces: «leer_archivo<|channel|>…»)
    nombre = recortar(nombre);
    if (hn) for (const auto & h : hn->hs) if (h.nombre != nombre && nombre_api(h.nombre) == nombre) { nombre = h.nombre; break; }
    jsonv a = recortar(args).empty() ? jsonv::object() : jsonv::parse(args, nullptr, false);
    if (a.is_discarded()) a = args;
    return texto_llamada(nombre, a);
}

// ------------------------------------------------------------------ lo aprendido
// Los modelos que no admiten herramientas aparte (hasta que se cierre Cece).
class SinHerramientas {
  public:
    static SinHerramientas & uno() { static SinHerramientas s; return s; }
    bool es(const std::string & id) { std::lock_guard<std::mutex> l(mu_); return v_.count(id) > 0; }
    void apuntar(const std::string & id) { std::lock_guard<std::mutex> l(mu_); v_.insert(id); }
  private:
    std::mutex mu_;
    std::set<std::string> v_;
};
// Gemini firma cada llamada y quiere la firma de vuelta: se guarda aparte (en la conversación no cabe).
class FirmasGoogle {
  public:
    static FirmasGoogle & uno() { static FirmasGoogle f; return f; }
    static std::string huella(const std::string & nombre, const jsonv & args) { return nombre + " " + args.dump(-1, ' ', false, jsonv::error_handler_t::replace); }
    void poner(const std::string & h, const std::string & firma) {
        std::lock_guard<std::mutex> l(mu_);
        if (v_.emplace(h, firma).second) orden_.push_back(h);
        else v_[h] = firma;
        while (orden_.size() > 2000) { v_.erase(orden_.front()); orden_.pop_front(); }
    }
    // (sin ella, lo que dice Google que se ponga cuando la conversación viene de otro sitio)
    std::string de(const std::string & h) {
        std::lock_guard<std::mutex> l(mu_);
        const auto it = v_.find(h);
        return it == v_.end() ? "skip_thought_signature_validator" : it->second;
    }
  private:
    std::mutex mu_;
    std::unordered_map<std::string, std::string> v_;
    std::deque<std::string> orden_;
};

}  // namespace cece
