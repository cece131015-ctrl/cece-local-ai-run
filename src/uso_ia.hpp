// uso_ia.hpp - ☁️ varias IA por API key como si fueran una sola.
//
// Lleva la cuenta de lo que se usa de cada modelo (por minuto y por día), aprende sus límites de lo que contesta la empresa (las
// cabeceras «x-ratelimit-…» y el texto de los errores), deja descansar a la que está llena o falla, y dice a cuál preguntar en cada
// momento: la mejor que tenga sitio para esa petición.  Con «cloud:auto» elige siempre; con un modelo elegido por ti, solo entra
// si ese no puede contestar.
//
// La idea (un solo punto de entrada, límites por clave y pasar a la siguiente) es la de FreeLLMAPI (github.com/tashfeenahmed/
// freellmapi, MIT); el código es propio.  Usa tus claves tal cual: no reparte entre varias cuentas para esquivar un límite.
//
// UserAndChats/uso-ia.json: lo aprendido y lo gastado.  UserAndChats/nube.json: {"relevo", "orden", "usar": {"groq": true…}}
#pragma once

#include "proveedores.hpp"

#include <chrono>
#include <cmath>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace cece {

// ------------------------------------------------------------------ lo que dicen los errores
// Una petición que no se puede hacer así: qué le pasa a la empresa (o al modelo) y cuánto dura.
enum class FalloIA { Ninguno, Red, Lleno, Grande, Clave, SinSaldo, NoEsta, Peticion, Servidor };

inline FalloIA que_fallo(int http, const std::string & error) {
    const std::string m = minus(error);
    const auto dice = [&](std::initializer_list<const char *> l) { for (const char * x : l) if (contiene(m, x)) return true; return false; };
    if (http == 0) return FalloIA::Red;
    if (http == 413 || dice({"request too large", "context length", "context_length", "maximum context", "prompt is too long", "too many tokens", "input token count", "reduce the length", "exceeds the context"}))
        return FalloIA::Grande;
    if (http == 402 || dice({"insufficient_quota", "insufficient balance", "insufficient credit", "payment required", "exceeded your current quota", "out of credits", "credit balance is too low"}))
        return FalloIA::SinSaldo;
    if (http == 401 || (http == 403 && dice({"api key", "api_key", "authentication", "unauthorized", "invalid key"}))) return FalloIA::Clave;
    if (http == 400 && dice({"api key not valid", "invalid api key", "incorrect api key"})) return FalloIA::Clave;  // (Google)
    if (http == 429 || dice({"rate limit", "too many requests", "resource_exhausted"})) return FalloIA::Lleno;
    if (http == 403 || http == 404 || http == 410 || dice({"no endpoints found", "does not exist", "model_not_found", "decommissioned", "no longer available"})) return FalloIA::NoEsta;
    if (http >= 500 || http == 408 || dice({"overloaded", "degraded"})) return FalloIA::Servidor;
    return http >= 400 ? FalloIA::Peticion : FalloIA::Ninguno;
}

// «2m59.56s», «7.66s», «340ms», «45» o la hora en segundos o milisegundos (como la da cada una) → segundos desde ahora.
inline double segundos_de_reinicio(const std::string & v_in) {
    const std::string v = minus(recortar(v_in));
    if (v.empty()) return 0;
    double total = 0;
    size_t i = 0;
    bool unidad = false;
    while (i < v.size() && (std::isdigit((unsigned char) v[i]) || v[i] == '.')) {
        char * fin = nullptr;
        const double n = std::strtod(v.c_str() + i, &fin);
        i = (size_t) (fin - v.c_str());
        if (v.compare(i, 2, "ms") == 0) { total += n / 1000; i += 2; unidad = true; }
        else if (i < v.size() && v[i] == 'd') { total += n * 86400; ++i; unidad = true; }
        else if (i < v.size() && v[i] == 'h') { total += n * 3600; ++i; unidad = true; }
        else if (i < v.size() && v[i] == 'm') { total += n * 60; ++i; unidad = true; }
        else if (i < v.size() && v[i] == 's') { total += n; ++i; unidad = true; }
        else { total += n; break; }
    }
    if (!unidad && total > 1e12) total /= 1000;
    if (!unidad && total > 1e9) total -= (double) std::time(nullptr);
    return total > 0 && total < 7 * 86400 ? total : 0;
}

// ------------------------------------------------------------------ la cuenta
struct LimitesIA { long tpm = 0, tpd = 0, rpm = 0, rpd = 0; };

struct CuentaIA {
    std::deque<std::pair<int64_t, long>> minuto;  // (cuándo, tokens) de los últimos 60 s
    std::string dia;                              // el día (UTC) de estas cuentas
    long pet_dia = 0, tok_dia = 0;
    LimitesIA lim;
    long quedan = -1;            // tokens que quedaban este minuto, según la empresa
    int64_t quedan_hasta = 0;    // y cuándo se rellena
    int64_t descansa = 0;        // hasta cuándo no se le pregunta
    std::string por;             // por qué
    int fallos = 0;              // seguidos
    long bien = 0, mal = 0;
    double tok_s = 0, factor = 0;  // lo que escribe; y tokens de verdad por cada uno que se calcula
};

class UsoIA {
  public:
    static UsoIA & una() { static UsoIA u; return u; }

    static int64_t ya() { return (int64_t) std::time(nullptr); }

    // Lo que cuenta de una petición: lo leído y lo escrito.
    void bien(const std::string & id, long entrada, long calculados, long salida, double segundos) {
        std::lock_guard<std::mutex> l(mu_);
        CuentaIA & c = de(id);
        hoy(c);
        const long t = std::max(0L, entrada) + std::max(0L, salida);
        c.minuto.push_back({ya(), t});
        ++c.pet_dia;
        c.tok_dia += t;
        ++c.bien;
        c.fallos = 0;
        c.descansa = 0;
        c.por.clear();
        if (salida >= 16 && segundos > 0.2) {
            const double v = salida / segundos;
            c.tok_s = c.tok_s > 0 ? 0.7 * c.tok_s + 0.3 * v : v;
        }
        if (entrada > 200 && calculados > 200) {
            const double f = std::clamp((double) entrada / calculados, 0.5, 2.5);
            c.factor = c.factor > 0 ? 0.6 * c.factor + 0.4 * f : f;
        }
        empresa(id).descansa = 0;
        guardar();
    }

    // Falló: qué, y cuánto descansa.  `espera`: los segundos que pidió la empresa (0: no lo dijo).
    void mal(const std::string & id, FalloIA f, const std::string & error, double espera) {
        if (f == FalloIA::Ninguno || f == FalloIA::Peticion) return;
        std::lock_guard<std::mutex> l(mu_);
        CuentaIA & c = de(id);
        ++c.mal;
        leer_limites(c, error);
        if (f == FalloIA::Grande) { guardar(); return; }  // (no está llena: esa petición no le cabe)
        ++c.fallos;
        const std::string m = minus(error);
        const bool diario = contiene(m, "per day") || contiene(m, "daily") || contiene(m, "(tpd)") || contiene(m, "(rpd)") || contiene(m, "free_tier_requests, limit");
        const auto escalon = [&](std::initializer_list<int> s) { return (double) *(s.begin() + std::min<size_t>((size_t) c.fallos - 1, s.size() - 1)); };
        double t = 0;
        const char * por = "";
        bool todas = false;  // (es de la clave o de la empresa: ninguno de sus modelos)
        switch (f) {
            case FalloIA::Lleno: t = espera > 0 ? espera : diario ? 3600 : escalon({60, 120, 600, 3600}); por = diario ? "daily limit reached" : "per-minute limit reached"; break;
            case FalloIA::SinSaldo: t = 6 * 3600; por = "no credit left"; todas = true; break;
            case FalloIA::Clave: t = 1800; por = "the key isn't valid"; todas = true; break;
            case FalloIA::NoEsta: t = 24 * 3600; por = "this key can't use this model"; break;
            case FalloIA::Red: t = escalon({10, 30, 120, 600}); por = "couldn't connect"; todas = true; break;
            default: t = escalon({20, 60, 300, 900}); por = "its server is failing"; break;
        }
        CuentaIA & d = todas ? empresa(id) : c;
        d.descansa = ya() + (int64_t) std::ceil(std::clamp(t, 1.0, 86400.0));
        d.por = por;
        guardar();
    }

    // Las cabeceras de la respuesta («x-ratelimit-limit-tokens: 8000»…).
    void cabeceras(const std::string & id, const std::map<std::string, std::string> & h) {
        if (h.empty()) return;
        std::lock_guard<std::mutex> l(mu_);
        CuentaIA & c = de(id);
        const auto n = [&](const char * k) { const auto it = h.find(k); return it == h.end() ? -1L : std::atol(it->second.c_str()); };
        const auto t = [&](const char * k) { const auto it = h.find(k); return it == h.end() ? 0.0 : segundos_de_reinicio(it->second); };
        const auto poner = [](long & a, long v) { if (v > 0) a = v; };
        poner(c.lim.tpm, n("x-ratelimit-limit-tokens"));
        poner(c.lim.tpm, n("x-ratelimit-limit-tokens-minute"));
        poner(c.lim.tpd, n("x-ratelimit-limit-tokens-day"));
        poner(c.lim.rpm, n("x-ratelimit-limit-requests-minute"));
        poner(c.lim.rpd, n("x-ratelimit-limit-requests-day"));
        // (en Groq, «requests» a secas es por día; en las demás, por minuto)
        if (const long r = n("x-ratelimit-limit-requests"); r > 0) (empieza(id, "groq:") ? c.lim.rpd : c.lim.rpm) = r;
        long q = n("x-ratelimit-remaining-tokens");
        if (q < 0) q = n("x-ratelimit-remaining-tokens-minute");
        if (q >= 0) {
            c.quedan = q;
            double s = t("x-ratelimit-reset-tokens");
            if (s <= 0) s = t("x-ratelimit-reset-tokens-minute");
            c.quedan_hasta = ya() + (int64_t) std::ceil(s > 0 ? std::min(s, 60.0) : 60.0);
        }
    }
    void aprender_del_error(const std::string & id, const std::string & error) {
        std::lock_guard<std::mutex> l(mu_);
        leer_limites(de(id), error);
    }

    // ¿Le cabe ahora una petición de `tokens`?  Los segundos que faltan: 0 ya, -1 no le cabe nunca.
    double espera(const std::string & id, long tokens, std::string * por = nullptr) {
        std::lock_guard<std::mutex> l(mu_);
        const int64_t t = ya();
        const auto decir = [&](const std::string & s, double r) { if (por) *por = s; return r; };
        if (const CuentaIA & e = empresa(id); e.descansa > t) return decir(e.por, (double) (e.descansa - t));
        CuentaIA & c = de(id);
        hoy(c);
        if (c.descansa > t) return decir(c.por, (double) (c.descansa - t));
        if (c.lim.tpm > 0 && tokens > c.lim.tpm) return decir("allows " + std::to_string(c.lim.tpm) + " tokens per minute", -1);
        const double noche = (double) (86400 - t % 86400);
        if (c.lim.rpd > 0 && c.pet_dia >= c.lim.rpd) return decir("daily limit reached", noche);
        if (c.lim.tpd > 0 && c.tok_dia + tokens > c.lim.tpd) return decir("daily limit reached", noche);
        while (!c.minuto.empty() && c.minuto.front().first <= t - 60) c.minuto.pop_front();
        if (c.lim.rpm > 0 && (long) c.minuto.size() >= c.lim.rpm) return decir("per-minute limit reached", (double) (c.minuto.front().first + 60 - t));
        if (c.lim.tpm > 0) {
            if (c.quedan >= 0 && c.quedan_hasta > t && tokens > c.quedan) return decir("per-minute limit reached", (double) (c.quedan_hasta - t));
            long usados = 0;
            for (const auto & x : c.minuto) usados += x.second;
            for (const auto & x : c.minuto) {
                if (usados + tokens <= c.lim.tpm) break;
                usados -= x.second;
                if (usados + tokens <= c.lim.tpm) return decir("per-minute limit reached", (double) std::max<int64_t>(1, x.first + 60 - t));
            }
        }
        return 0;
    }

    CuentaIA cuenta(const std::string & id) {
        std::lock_guard<std::mutex> l(mu_);
        CuentaIA & c = de(id);
        hoy(c);
        const int64_t t = ya();
        while (!c.minuto.empty() && c.minuto.front().first <= t - 60) c.minuto.pop_front();
        CuentaIA r = c;
        if (const CuentaIA & e = empresa(id); e.descansa > r.descansa) { r.descansa = e.descansa; r.por = e.por; }
        return r;
    }
    // Otra clave, o pediste probarla: lo de antes ya no cuenta.
    void olvidar(const std::string & prov) {
        std::lock_guard<std::mutex> l(mu_);
        for (auto & [k, c] : c_)
            if (empieza(k, prov + ":")) { c.descansa = 0; c.por.clear(); c.fallos = 0; c.lim = {}; c.quedan = -1; c.minuto.clear(); }
        guardar(true);
    }

  private:
    std::mutex mu_;
    std::map<std::string, CuentaIA> c_;
    std::chrono::steady_clock::time_point guardado_{};

    UsoIA() {
        std::string t;
        if (!leer_archivo(carpeta_usuario() / "uso-ia.json", t)) return;
        const auto j = nlohmann::json::parse(t, nullptr, false);
        if (!j.is_object()) return;
        for (const auto & [k, x] : j.items()) try {
            CuentaIA c;
            c.dia = x.value("dia", std::string());
            c.pet_dia = x.value("peticiones", 0L);
            c.tok_dia = x.value("tokens", 0L);
            if (x.contains("limites")) { const auto & l = x["limites"]; c.lim = {l.at(0).get<long>(), l.at(1).get<long>(), l.at(2).get<long>(), l.at(3).get<long>()}; }
            c.descansa = x.value("descansa", (int64_t) 0);
            c.por = x.value("por", std::string());
            c.bien = x.value("bien", 0L);
            c.mal = x.value("mal", 0L);
            c.tok_s = x.value("tok_s", 0.0);
            c.factor = x.value("factor", 0.0);
            c_[k] = c;
        } catch (...) {}
    }
    CuentaIA & de(const std::string & id) { return c_[id]; }
    CuentaIA & empresa(const std::string & id) { return c_[id.substr(0, id.find(':')) + ":*"]; }
    static void hoy(CuentaIA & c) {
        const std::string d = std::to_string(ya() / 86400);
        if (c.dia != d) { c.dia = d; c.pet_dia = c.tok_dia = 0; }
    }
    // «… on tokens per minute (TPM): Limit 8000, Requested 18745»
    static void leer_limites(CuentaIA & c, const std::string & error) {
        const std::string m = minus(error);
        const size_t i = m.find("limit ");
        long v = 0;
        for (size_t k = i; k != std::string::npos; k = m.find("limit ", k + 1)) {
            size_t j = k + 6;
            while (j < m.size() && m[j] == ' ') ++j;
            if (j < m.size() && std::isdigit((unsigned char) m[j])) { v = std::atol(m.c_str() + j); break; }
        }
        if (v <= 0) return;
        if (contiene(m, "tokens per minute")) c.lim.tpm = v;
        else if (contiene(m, "tokens per day")) c.lim.tpd = v;
        else if (contiene(m, "requests per minute")) c.lim.rpm = v;
        else if (contiene(m, "requests per day")) c.lim.rpd = v;
    }
    void guardar(bool ahora_mismo = false) {
        const auto t = std::chrono::steady_clock::now();
        if (!ahora_mismo && guardado_.time_since_epoch().count() != 0 && t - guardado_ < std::chrono::seconds(2)) return;
        guardado_ = t;
        nlohmann::json j = nlohmann::json::object();
        for (const auto & [k, c] : c_) {
            if (c.bien + c.mal + c.descansa == 0) continue;
            j[k] = {{"dia", c.dia}, {"peticiones", c.pet_dia}, {"tokens", c.tok_dia}, {"limites", {c.lim.tpm, c.lim.tpd, c.lim.rpm, c.lim.rpd}}, {"descansa", c.descansa},
                    {"por", c.por}, {"bien", c.bien}, {"mal", c.mal}, {"tok_s", c.tok_s}, {"factor", c.factor}};
        }
        escribir_archivo(carpeta_usuario() / "uso-ia.json", j.dump(1, ' ', false, nlohmann::json::error_handler_t::replace));
    }
};

// ------------------------------------------------------------------ a quién preguntar
struct AjustesNube {
    bool relevo = true;            // si el modelo que elegiste no puede, contesta otra de tus IA
    std::string orden = "smart";   // smart (la que más sabe), fast (la que más corre) o balanced
    std::map<std::string, bool> usar;
    bool usa(const Proveedor & p) const { const auto it = usar.find(p.id); return it != usar.end() ? it->second : !p.pago; }
};
inline fs::path ruta_nube() { return carpeta_usuario() / "nube.json"; }
inline AjustesNube ajustes_nube() {
    AjustesNube a;
    std::string t;
    if (!leer_archivo(ruta_nube(), t)) return a;
    const auto j = nlohmann::json::parse(t, nullptr, false);
    if (!j.is_object()) return a;
    try {
        a.relevo = j.value("relevo", true);
        a.orden = j.value("orden", a.orden);
        if (j.contains("usar") && j["usar"].is_object())
            for (const auto & [k, v] : j["usar"].items()) if (v.is_boolean()) a.usar[k] = v.get<bool>();
    } catch (...) {}
    if (a.orden != "fast" && a.orden != "balanced") a.orden = "smart";
    return a;
}
inline bool guardar_nube(const AjustesNube & a) {
    nlohmann::json u = nlohmann::json::object();
    for (const auto & [k, v] : a.usar) u[k] = v;
    return escribir_archivo(ruta_nube(), nlohmann::json({{"relevo", a.relevo}, {"orden", a.orden}, {"usar", u}}).dump(1));
}

struct CandidatoIA {
    Destino d;
    double nota = 0, espera = 0;  // espera: segundos hasta que pueda (0: ya)
    std::string por;
};

// Lo rápida que suele ser cada una, hasta que se mida.
inline double prisa_de(const Proveedor & p) {
    const std::string id = p.id;
    return id == "cerebras" ? 95 : id == "groq" ? 90 : id == "google" ? 60 : id == "mistral" ? 60 : 45;
}

// Los modelos que pueden contestar a algo de `tokens` (con imágenes o sin ellas), del que primero toca al último.  `menos`: el que
// ya falló.  Los que tienen que esperar un poco van detrás; los que no pueden, fuera.
inline std::vector<CandidatoIA> candidatos_ia(long tokens, bool imagenes, const std::string & menos = "") {
    const AjustesNube a = ajustes_nube();
    std::vector<CandidatoIA> r;
    for (const Proveedor * p : todos_los_proveedores()) {
        if (!a.usa(*p) || !empresa_lista(*p)) continue;
        const ModelosDe md = modelos_de(*p);
        std::vector<CandidatoIA> suyos;
        std::vector<std::string> ms = md.lista;
        if (!md.modelo.empty() && std::find(ms.begin(), ms.end(), md.modelo) == ms.end()) ms.push_back(md.modelo);
        for (const auto & m : ms) {
            // (en las que mezclan gratis y de pago, uno de pago solo si lo elegiste tú)
            if (mezcla_de_pago(*p) && !modelo_gratis(m) && !(md.elegido && m == md.modelo)) continue;
            CandidatoIA c;
            c.d.prov = p;
            c.d.modelo = m;
            if (c.d.id() == menos) continue;
            const DatoModelo dm = dato_de(*p, m);
            if (dm.ctx > 0 && tokens + 512 > dm.ctx) continue;
            if (imagenes && !modelo_ve(*p, m)) continue;
            c.espera = UsoIA::una().espera(c.d.id(), tokens, &c.por);
            if (c.espera < 0 || c.espera > 90) continue;
            const CuentaIA u = UsoIA::una().cuenta(c.d.id());
            const double prisa = u.tok_s > 0 ? std::min(100.0, 25 + 20 * std::log10(std::max(1.0, u.tok_s)) * 1.4) : prisa_de(*p);
            const double sabe = talento(m) + (m == md.modelo ? 12 : 0);  // (el que elegiste para esa empresa, con ventaja)
            c.nota = (a.orden == "fast" ? prisa + 0.25 * sabe : a.orden == "balanced" ? 0.5 * prisa + 0.6 * sabe : sabe + 0.08 * prisa) - 8 * std::min(u.fallos, 4);
            suyos.push_back(c);
        }
        std::sort(suyos.begin(), suyos.end(), [](const CandidatoIA & x, const CandidatoIA & y) { return x.nota > y.nota; });
        if (suyos.size() > 3) suyos.resize(3);
        r.insert(r.end(), suyos.begin(), suyos.end());
    }
    std::sort(r.begin(), r.end(), [](const CandidatoIA & x, const CandidatoIA & y) {
        if ((x.espera > 3) != (y.espera > 3)) return x.espera <= 3;
        if (x.espera > 3) return x.espera < y.espera;
        return x.nota > y.nota;
    });
    if (r.size() > 10) r.resize(10);
    return r;
}

}  // namespace cece
