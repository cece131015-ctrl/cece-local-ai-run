// tunel.hpp - 🌍 use Cece from outside: an SSH tunnel to the Internet and a tunnel for the network at home.
//
// Whatever comes through an SSH tunnel looks like it comes from this computer (127.0.0.1), and cece trusts this computer.  That's
// why a tunnel never leads to the panel or to the API directly, but to a door (Puerta) of its own, which only listens for it:
//
//   · the page of the phone (/movil), after giving the key of this tunnel (random, new every time) and, besides, after pairing
//     with the 6-digit code, as at home;
//   · the API (/v1/…), only with an API key (`cece api-keys create`), even if at home it asks for none;
//   · nothing else.  From the Internet, the console, the apps and the agents that control the PC are off unless they're turned on.
//
// Nothing opens by itself: a tunnel is opened by the user, and it closes by itself after some hours or with cece.
#pragma once

#include "agentes.hpp"
#include "claves_api.hpp"
#include "integrar.hpp"
#include "motor_ik.hpp"
#include "movil.hpp"
#include "util.hpp"

#include <cpp-httplib/httplib.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <random>
#include <regex>
#include <string>
#include <thread>

namespace cece {
namespace tunel {

using json = nlohmann::json;
using reloj = std::chrono::steady_clock;

inline std::string azar(int letras) {
    std::random_device rd;
    static const char * abc = "abcdefghijkmnpqrstuvwxyz23456789";  // (32: without 0/o or 1/l)
    std::string s;
    for (int i = 0; i < letras; ++i) s += abc[rd() & 31];
    return s;
}

// An address of a network at home (or this computer).
inline bool es_de_casa(std::string ip) {
    if (empieza(ip, "::ffff:")) ip = ip.substr(7);
    if (ip == "::1" || empieza(minus(ip), "fe80:")) return true;
    in_addr a{};
    if (inet_pton(AF_INET, ip.c_str(), &a) != 1) return false;
    const uint32_t n = ntohl(a.s_addr);
    return (n >> 24) == 127 || (n >> 24) == 10 || (n >> 20) == 0xAC1 || (n >> 16) == 0xC0A8 || (n >> 16) == 0xA9FE;
}

// ------------------------------------------------------------------ 🚪 the door

class Puerta {
  public:
    struct Opciones {
        std::string escucha = "127.0.0.1";
        int puerto = 0;              // (0: any free one)
        int puerto_panel = 8080, puerto_movil = 0;  // (0: the phone server is off)
        std::string clave_api;       // the one given with --clave, if any
        bool solo_casa = false, control = false, https = false;
    };

    bool abrir(const Opciones & o, std::string & err) {
        o_ = o;
        clave_ = azar(32);           // 160 bits
        sesion_ = azar(32);
        const auto h = [this](const httplib::Request & q, httplib::Response & r) { atender(q, r); };
        srv_.Get(".*", h);
        srv_.Post(".*", h);
        srv_.Delete(".*", h);
        srv_.set_read_timeout(60, 0);
        srv_.set_write_timeout(3600, 0);
        srv_.set_payload_max_length((size_t) 256 << 20);
        srv_.set_exception_handler([](const httplib::Request &, httplib::Response & r, std::exception_ptr) { mal(r, 500, "internal error"); });
        if (o_.puerto > 0 ? !srv_.bind_to_port(o_.escucha, o_.puerto) : (o_.puerto = srv_.bind_to_any_port(o_.escucha)) <= 0) {
            err = "I can't listen on port " + std::to_string(o_.puerto) + " (is it in use?)";
            return false;
        }
        hilo_ = std::thread([this] { srv_.listen_after_bind(); });
        return true;
    }
    ~Puerta() {
        srv_.stop();
        if (hilo_.joinable()) hilo_.join();
    }
    int puerto() const { return o_.puerto; }
    const std::string & clave() const { return clave_; }
    uint64_t entradas() const { return entradas_; }
    uint64_t rechazos() const { return rechazos_; }

  private:
    static void mal(httplib::Response & r, int estado, const std::string & m) {
        r.status = estado;
        r.set_content(json({{"error", {{"message", m}}}}).dump(), "application/json; charset=utf-8");
    }
    static std::vector<std::pair<std::string, std::string>> cookies(const httplib::Request & q) {
        std::vector<std::pair<std::string, std::string>> v;
        std::istringstream in(q.get_header_value("Cookie"));
        for (std::string x; std::getline(in, x, ';');) {
            x = recortar(x);
            const size_t i = x.find('=');
            if (i != std::string::npos) v.push_back({x.substr(0, i), x.substr(i + 1)});
        }
        return v;
    }
    // Too many wrong keys: a minute without trying any (what's already in goes on).
    bool frenado() {
        std::lock_guard<std::mutex> l(mu_);
        return reloj::now() < hasta_;
    }
    void fallo() {
        ++rechazos_;
        std::lock_guard<std::mutex> l(mu_);
        const auto t = reloj::now();
        if (t - desde_ > std::chrono::minutes(1)) { desde_ = t; fallos_ = 0; }
        if (++fallos_ >= 10) { hasta_ = t + std::chrono::minutes(1); fallos_ = 0; }
    }

    void atender(const httplib::Request & q, httplib::Response & r) {
        r.set_header("Referrer-Policy", "no-referrer");
        r.set_header("X-Content-Type-Options", "nosniff");
        r.set_header("X-Robots-Tag", "noindex");
        if (o_.solo_casa && !es_de_casa(q.remote_addr)) return mal(r, 403, "only from the network at home");
        // --- the API: those routes and no others, and always with a key
        static const std::set<std::string> api_get = {"/v1/models"}, api_post = {"/v1/chat/completions", "/v1/responses", "/v1/messages", "/v1/messages/count_tokens"};
        if (empieza(q.path, "/v1")) {
            if (!(q.method == "GET" ? api_get : api_post).count(q.path)) return mal(r, 404, "not found");
            if (frenado()) return mal(r, 429, "too many wrong keys: wait a minute");
            std::string a = q.get_header_value("Authorization");
            a = empieza(a, "Bearer ") ? a.substr(7) : q.get_header_value("x-api-key");
            if (a.empty() || !((!o_.clave_api.empty() && iguales_seguro(a, o_.clave_api)) || ClavesApi::una().valida(a))) {
                if (!a.empty()) fallo();
                return mal(r, 401, "through a tunnel the API needs a key: create one on the PC with «cece api-keys create NAME» (Authorization: Bearer …)");
            }
            ++entradas_;
            httplib::Headers h;
            for (const char * k : {"Authorization", "x-api-key", "anthropic-version", "anthropic-beta"}) if (q.has_header(k)) h.emplace(k, q.get_header_value(k));
            return pasar(q, r, o_.puerto_panel, q.path, h);
        }
        // --- the page: the key of the tunnel first
        if (q.path == "/puerta" && q.method == "POST") {
            if (frenado()) return mal(r, 429, "too many wrong keys: wait a minute");
            const json j = json::parse(q.body, nullptr, false);
            const std::string c = j.is_object() && j.contains("clave") && j["clave"].is_string() ? recortar(j["clave"].get<std::string>()) : "";
            if (!contiene(minus(q.get_header_value("Content-Type")), "json") || !iguales_seguro(c, clave_)) { fallo(); return mal(r, 403, "that isn't the key"); }
            r.set_header("Set-Cookie", "cece_puerta=" + sesion_ + "; Path=/; HttpOnly; SameSite=Strict" + (o_.https ? "; Secure" : ""));
            r.set_content("{\"ok\":true}", "application/json");
            return;
        }
        bool dentro = false;
        std::string otras;
        for (const auto & [k, v] : cookies(q)) {
            if (k == "cece_puerta") dentro = dentro || iguales_seguro(v, sesion_);
            else otras += (otras.empty() ? "" : "; ") + k + "=" + v;
        }
        if (!dentro) {
            if (q.method != "GET" || (q.path != "/" && q.path != "/movil")) return mal(r, 401, "the key of the tunnel is missing");
            r.set_header("Cache-Control", "no-store");
            r.set_header("X-Frame-Options", "DENY");
            r.set_header("Content-Security-Policy", "default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; img-src data:; connect-src 'self'; form-action 'none'; base-uri 'none'");
            r.set_content(pagina(), "text/html; charset=utf-8");
            return;
        }
        if (o_.puerto_movil <= 0) return mal(r, 503, "the phone page is off on the PC (cece settings movil yes): through the tunnel there's only the API, at /v1");
        ++entradas_;
        httplib::Headers h;
        for (const char * k : {"Range", "If-Range", "X-Cece-Movil", "Accept"}) if (q.has_header(k)) h.emplace(k, q.get_header_value(k));
        if (!otras.empty()) h.emplace("Cookie", otras);
        if (!o_.control) h.emplace("X-Cece-Fuera", "1");  // (the phone server turns off what controls the PC)
        pasar(q, r, o_.puerto_movil, q.target.empty() ? q.path : q.target, h);
    }

    // Passes it on as it comes, without waiting for the end (the answers of the AI, the movies).
    static void pasar(const httplib::Request & q, httplib::Response & r, int puerto, const std::string & destino, const httplib::Headers & h) {
        auto c = std::make_shared<httplib::Client>("127.0.0.1", puerto);
        c->set_read_timeout(3600, 0);
        auto s = std::make_shared<httplib::ClientImpl::StreamHandle>(c->open_stream(q.method, destino, {}, h, q.body, q.get_header_value("Content-Type")));
        if (!s->is_valid()) return mal(r, 502, "Cece doesn't answer");
        r.status = s->response->status;
        std::string tipo = "application/octet-stream";
        for (const auto & [k, v] : s->response->headers) {
            const std::string m = minus(k);
            if (m == "content-type") tipo = v;
            else if (m != "content-length" && m != "transfer-encoding" && m != "connection" && m != "keep-alive" && m != "server" && m != "referrer-policy") r.headers.emplace(k, v);
        }
        const_cast<httplib::Request &>(q).ranges.clear();  // (the part of the file is already cut)
        r.set_chunked_content_provider(tipo, [c, s](size_t, httplib::DataSink & sink) {
            char b[16384];
            const auto n = s->read(b, sizeof b);
            if (n > 0) return sink.write(b, (size_t) n);
            if (n < 0) return false;
            sink.done();
            return true;
        });
    }

  public:
    // What someone sees before giving the key (and what a chat shows of the link).  It doesn't say whose it is.
    static std::string pagina() {
        return R"HTML(<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover"><meta name="theme-color" content="#000000">
<title>Cece · private access</title><meta name="description" content="A private door to a Cece at home. You need its key to get in.">
<meta property="og:type" content="website"><meta property="og:site_name" content="Cece"><meta property="og:title" content="Cece · private access"><meta property="og:description" content="A private door to a Cece at home. You need its key to get in.">
<link rel="icon" href="data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 96 96'%3E%3Crect width='96' height='96' rx='22'/%3E%3Cpath d='M30 52a13 13 0 0 1-3-25 16 16 0 0 1 30-6 14 14 0 0 1 12 6 13 13 0 0 1-3 25v18H30z' fill='%23ededef'/%3E%3Cpath d='M30 63h36' stroke='%236b8dff' stroke-width='4'/%3E%3C/svg%3E">
<style>:root{color-scheme:dark}*{box-sizing:border-box}body{margin:0;min-height:100dvh;display:grid;place-items:center;padding:24px;background:radial-gradient(70% 45% at 50% 0,#6b8dff1f,transparent),#000;color:#ededef;font:16px/1.5 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif}
main{width:min(380px,100%);text-align:center}.logo{width:84px;height:84px;margin:0 auto 18px;border-radius:24px;background:#151517;border:1px solid #27272a;display:grid;place-items:center}
h1{margin:0;font-size:28px;letter-spacing:-.02em}.sub{margin:6px 0 26px;color:#94949c}form{display:grid;gap:12px;text-align:left}label{font-size:14px;color:#94949c}
.campo{display:flex;border:1px solid #27272a;border-radius:14px;background:#0b0b0c}.campo:focus-within{border-color:#6b8dff;box-shadow:0 0 0 3px #6b8dff33}
input{flex:1;min-width:0;font:inherit;font-size:16px;padding:14px;border:0;background:none;color:inherit;outline:0}button{font:inherit;border:0;cursor:pointer;border-radius:14px}
.ver{background:none;color:#94949c;padding:0 14px}.entrar{padding:14px;background:#ededef;color:#000;font-weight:600}.entrar:disabled{opacity:.5}button:focus-visible{outline:3px solid #6b8dff;outline-offset:2px}
#m{min-height:1.5em;margin:0;text-align:center;color:#94949c}#m.mal{color:#ff7b72}.pie{margin:22px 0 0;font-size:13px;color:#77777f}</style></head>
<body><main><div class="logo"><svg viewBox="16 8 64 72" width="50" aria-hidden="true"><path d="M30 52a13 13 0 0 1-3-25 16 16 0 0 1 30-6 14 14 0 0 1 12 6 13 13 0 0 1-3 25v18H30z" fill="#ededef"/><path d="M30 63h36" stroke="#6b8dff" stroke-width="4"/></svg></div><h1>Cece</h1><p class="sub">Private access</p>
<form id="f"><label for="c">Key of the tunnel</label><div class="campo"><input id="c" type="password" autocomplete="off" autocapitalize="off" autocorrect="off" spellcheck="false" autofocus><button type="button" class="ver" id="v" aria-controls="c" aria-pressed="false">Show</button></div>
<button class="entrar" id="b">Enter</button><p id="m" role="status"></p></form><p class="pie">The key is on the computer, in Cece → Tunnels. It's a new one every time the tunnel opens.</p></main>
<script>const $=x=>document.getElementById(x),f=$('f'),c=$('c'),m=$('m'),b=$('b'),v=$('v'),dice=(t,mal)=>{m.textContent=t;m.className=mal?'mal':''};
v.onclick=()=>{const ver=c.type==='password';c.type=ver?'text':'password';v.textContent=ver?'Hide':'Show';v.setAttribute('aria-pressed',ver);c.focus()};
f.onsubmit=async e=>{e&&e.preventDefault();if(!c.value.trim())return dice('Type the key first',true),c.focus();b.disabled=true;dice('Opening…');
try{const r=await fetch('/puerta',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({clave:c.value})});if(r.ok){location.replace('/movil');return}
dice((await r.json()).error.message,true);c.select()}catch(x){dice("The computer doesn't answer: is Cece open there?",true)}b.disabled=false};
const enlace=()=>{if(location.hash.startsWith('#k=')){c.value=decodeURIComponent(location.hash.slice(3));history.replaceState(null,'',location.pathname);f.onsubmit()}};addEventListener('hashchange',enlace);enlace()</script></body></html>)HTML";
    }

  private:
    Opciones o_;
    httplib::Server srv_;
    std::thread hilo_;
    std::string clave_, sesion_;
    std::atomic<uint64_t> entradas_{0}, rechazos_{0};
    std::mutex mu_;
    int fallos_ = 0;
    reloj::time_point desde_{}, hasta_{};
};

// ------------------------------------------------------------------ 🔐 ssh

// How each one lets you in, without an account: NADA (it asks for nothing), CLAVE (any key does: one is made for that tunnel and thrown
// away) or DIALOGO (it «talks», but asks nothing: ssh only does it if it may ask questions).
enum class Entra { NADA, CLAVE, DIALOGO };
struct Servicio { const char * id; const char * nombre; Entra entra; std::vector<std::string> antes; const char * destino; const char * url; const char * nota; };
// Free, without an account.  Their HTTPS ends on their servers: they could read what goes through.
// (always as «cece@»: without a name, ssh would send them the one of your user in this computer)
inline const std::vector<Servicio> & servicios() {
    static const std::vector<Servicio> v = {
        {"localhost.run", "localhost.run", Entra::NADA, {"-R", "80:127.0.0.1:PUERTO"}, "nokey@localhost.run", R"(https://([a-z0-9-]+\.)+(lhr\.life|lhr\.rocks|lhr\.pro|localhost\.run)\b)", "free, no account; the address changes from time to time"},
        {"pinggy", "Pinggy", Entra::CLAVE, {"-p", "443", "-R0:127.0.0.1:PUERTO"}, "cece@free.pinggy.io", R"(https://([a-z0-9-]+\.)+(pinggy-free\.link|pinggy\.link|pinggy\.online|pinggy\.net|pinggy\.io)\b)", "free, 60 minutes each time; goes out by port 443, for networks that block SSH"},
        {"serveo", "Serveo", Entra::DIALOGO, {"-R", "80:127.0.0.1:PUERTO"}, "cece@serveo.net", R"(https://([a-z0-9-]+\.)+(serveo\.net|serveousercontent\.com)\b)", "free, no account; the browser shows a warning page of theirs first"},
    };
    return v;
}
// «user@host» or «user@host:port», and nothing that ssh could take as an option.
inline bool leer_destino(const std::string & t, std::string & quien, int & puerto) {
    static const std::regex re(R"(^([A-Za-z0-9_][A-Za-z0-9._-]{0,63}@[A-Za-z0-9][A-Za-z0-9.-]{0,252})(?::(\d{1,5}))?$)");
    std::smatch m;
    if (!std::regex_match(t, m, re)) return false;
    quien = m[1];
    puerto = m[2].matched ? std::atoi(m[2].str().c_str()) : 22;
    return puerto > 0 && puerto < 65536;
}
inline fs::path ruta_ssh() {
    if (const std::string p = entorno("CECE_PRUEBA_SSH"); !p.empty()) return ruta(p);
    std::error_code ec;
#if defined(_WIN32)
    const fs::path w = ruta(entorno("SystemRoot")) / "System32" / "OpenSSH" / "ssh.exe";
    if (fs::exists(w, ec)) return w;
    const char sep = ';';
    const char * nombre = "ssh.exe";
#else
    const char sep = ':';
    const char * nombre = "ssh";
#endif
    std::istringstream in(entorno("PATH"));
    for (std::string d; std::getline(in, d, sep);)
        if (!d.empty() && fs::is_regular_file(ruta(d) / nombre, ec)) return ruta(d) / nombre;
    return {};
}

// 🔑 A key for one tunnel: made when it opens and deleted when it closes.  It's nobody's, and yours are never used with those services.
class ClaveDePaso {
  public:
    ClaveDePaso() = default;
    ClaveDePaso(const ClaveDePaso &) = delete;
    ClaveDePaso & operator=(const ClaveDePaso &) = delete;
    ~ClaveDePaso() { borrar(); }
    bool crear(const fs::path & ssh, std::string & err) {
        borrar();
        std::error_code ec;
#if defined(_WIN32)
        fs::path hacer = ssh.parent_path() / "ssh-keygen.exe";
#else
        fs::path hacer = ssh.parent_path() / "ssh-keygen";
#endif
        if (!fs::exists(hacer, ec)) hacer = "ssh-keygen";
        dir_ = fs::temp_directory_path(ec) / ("cece-tunel-" + azar(12));  // (the temporary folder is only yours, and ssh demands that of a key)
        if (ec || !fs::create_directories(dir_, ec)) { err = "couldn't make a key for the tunnel"; dir_.clear(); return false; }
        fs::permissions(dir_, fs::perms::owner_all, ec);
        std::string salida;
        if (correr_con_tiempo({ruta_txt(hacer), "-q", "-t", "ed25519", "-N", "", "-C", "cece", "-f", ruta_txt(archivo())}, dir_, 30, salida) != 0 || !fs::exists(archivo(), ec)) {
            err = "couldn't make a key for the tunnel (ssh-keygen)";
            borrar();
            return false;
        }
        return true;
    }
    fs::path archivo() const { return dir_ / "clave"; }
    void borrar() {
        std::error_code ec;
        if (!dir_.empty()) fs::remove_all(dir_, ec);
        dir_.clear();
    }

  private:
    fs::path dir_;
};

struct Pedido {
    bool internet = false;
    std::string servicio = "localhost.run";  // or «propio»
    std::string destino;                     // propio: user@host[:port]
    int puerto = 8095;                       // casa: the port; propio: the one on that server
    int minutos = 480;                       // (0: until it's closed)
    bool control = false;                    // from the Internet, also the console, the apps and the agents
    int puerto_panel = 8080, puerto_movil = 8090;
    std::string clave_api;
};

class Tunel {
  public:
    ~Tunel() { cerrar(); }

    bool abrir(const Pedido & p, std::string & err) {
        std::lock_guard<std::mutex> lo(mu_orden_);
        cerrar_ya();
        std::vector<std::string> args;
        std::string url_re;
        fs::path ssh;
        Puerta::Opciones o;
        o.puerto_panel = p.puerto_panel;
        o.puerto_movil = p.puerto_movil;
        o.clave_api = p.clave_api;
        o.control = p.control || !p.internet;
        std::string url;
        if (!p.internet) {
            const std::string prueba = entorno("CECE_PRUEBA_IP_LAN"), ip = prueba.empty() ? movil::ip_lan() : prueba;
            if (ip.empty() || !es_de_casa(ip)) { err = ip.empty() ? "this computer isn't connected to any network" : "this computer isn't in a home network (its address is " + ip + ")"; return false; }
            o.escucha = ip;
            o.puerto = p.puerto;
            o.solo_casa = true;
            url = "http://" + ip + ":" + std::to_string(p.puerto);
        }
        std::string quien;
        int puerto_ssh = 22;
        const Servicio * s = nullptr;
        if (p.internet) {
            ssh = ruta_ssh();
            if (ssh.empty()) { err = "ssh isn't installed (Windows: Settings → Optional features → OpenSSH client)"; return false; }
            if (p.servicio == "propio") {
                if (!leer_destino(p.destino, quien, puerto_ssh)) { err = "write your server as user@host or user@host:port"; return false; }
            } else {
                for (const auto & x : servicios()) if (p.servicio == x.id) s = &x;
                if (!s) { err = "I don't know the service «" + p.servicio + "»"; return false; }
                o.https = true;
            }
        }
        auto puerta = std::make_unique<Puerta>();
        if (!puerta->abrir(o, err)) return false;
        if (p.internet) {
            args = {"-T", "-o", "ExitOnForwardFailure=yes", "-o", "ServerAliveInterval=30", "-o", "ServerAliveCountMax=3",
                    "-o", "StrictHostKeyChecking=accept-new", "-o", "ConnectTimeout=20", "-o", "ForwardAgent=no", "-o", "ForwardX11=no", "-o", "ControlMaster=no", "-o", "ControlPath=none"};
            const std::string local = std::to_string(puerta->puerto());
            if (s) {
                // (without your keys or your ssh settings: those services don't need to know who you are)
                for (const char * x : {"-F", "none", "-o", "IdentitiesOnly=yes", "-o", "IdentityAgent=none"}) args.push_back(x);
                if (s->entra == Entra::CLAVE) {
                    if (!clave_.crear(ssh, err)) return false;
                    for (const std::string & x : {std::string("-o"), std::string("BatchMode=yes"), std::string("-i"), ruta_txt(clave_.archivo())}) args.push_back(x);
                } else if (s->entra == Entra::DIALOGO)  // (ssh has no terminal here: if it did ask something, it would fail, not wait)
                    for (const char * x : {"-o", "IdentityFile=none", "-o", "PreferredAuthentications=keyboard-interactive", "-o", "NumberOfPasswordPrompts=1"}) args.push_back(x);
                else
                    for (const char * x : {"-o", "IdentityFile=none", "-o", "BatchMode=yes"}) args.push_back(x);
                for (std::string a : s->antes) {
                    if (const size_t i = a.find("PUERTO"); i != std::string::npos) a.replace(i, 6, local);
                    args.push_back(a);
                }
                args.push_back(s->destino);
                url_re = s->url;
            } else {
                // Only inside that server: whoever is there reaches it with their own ssh, or through an HTTPS web server.
                for (const std::string & x : {std::string("-o"), std::string("BatchMode=yes"), std::string("-N"), std::string("-v"), std::string("-p"), std::to_string(puerto_ssh), std::string("-R"),
                                              "127.0.0.1:" + std::to_string(p.puerto) + ":127.0.0.1:" + local, quien}) args.push_back(x);
                url = "http://127.0.0.1:" + std::to_string(p.puerto);
                url_re = "remote forward success";
            }
        }
        std::lock_guard<std::mutex> l(mu_);
        pedido_ = p;
        puerta_ = std::move(puerta);
        url_ = p.internet ? "" : url;
        error_.clear();
        abierto_ = true;
        fin_ = false;
        desde_ = ahora();
        cierre_ = p.minutos > 0 ? reloj::now() + std::chrono::minutes(p.minutos) : reloj::time_point::max();
        hilo_ = std::thread([this, ssh, args, url_re, url, propio = p.servicio == "propio", internet = p.internet] { vigilar(ssh, args, url_re, url, propio, internet); });
        return true;
    }

    void cerrar() {
        std::lock_guard<std::mutex> lo(mu_orden_);
        cerrar_ya();
    }
    bool abierto() { std::lock_guard<std::mutex> l(mu_); return abierto_; }

    json estado() {
        std::lock_guard<std::mutex> l(mu_);
        json j = {{"abierto", abierto_}, {"error", error_}};
        if (!abierto_ || !puerta_) return j;
        j["listo"] = !url_.empty();
        j["url"] = url_;
        j["clave"] = puerta_->clave();
        j["desde"] = desde_;
        j["control"] = pedido_.control || !pedido_.internet;
        j["pagina"] = pedido_.puerto_movil > 0;
        j["servicio"] = pedido_.internet ? pedido_.servicio : "casa";
        j["entradas"] = puerta_->entradas();
        j["rechazos"] = puerta_->rechazos();
        j["quedan"] = cierre_ == reloj::time_point::max() ? -1 : std::max<int64_t>(0, std::chrono::duration_cast<std::chrono::minutes>(cierre_ - reloj::now()).count());
        if (pedido_.internet && pedido_.servicio == "propio") {
            std::string q;
            int ps = 22;
            leer_destino(pedido_.destino, q, ps);
            j["como"] = "ssh -N -L " + std::to_string(pedido_.puerto) + ":127.0.0.1:" + std::to_string(pedido_.puerto) + (ps == 22 ? "" : " -p " + std::to_string(ps)) + " " + q;
        }
        if (!url_.empty()) {
            const std::string e = url_ + "/#k=" + puerta_->clave();
            j["enlace"] = e;
            j["qr"] = movil::qr_svg(e);
        }
        return j;
    }

    // 👁 The page as another device gets it: it's asked for through the address of the tunnel (from the Internet it goes out and comes
    // back), so if it shows, the tunnel works.
    json mirar() {
        std::string url;
        bool propio = false;
        int puerto = 0;
        {
            std::lock_guard<std::mutex> l(mu_);
            if (!abierto_ || !puerta_ || url_.empty()) return {{"ok", false}, {"abierto", abierto_}, {"html", Puerta::pagina()}};
            url = url_;
            propio = pedido_.internet && pedido_.servicio == "propio";
            puerto = puerta_->puerto();
        }
        if (propio) url = "http://127.0.0.1:" + std::to_string(puerto);  // (only there, inside that server, is it reachable)
        std::string out;
        std::vector<std::string> a = {"curl", "-sS", "--connect-timeout", "8", "--max-time", "15", "--max-filesize", "300000", "-H", "Accept: text/html", "-H", "Cache-Control: no-cache", "-w", "\n[[%{http_code} %{time_total}]]"};
        if (empieza(url, "http:")) a.insert(a.end(), {"--noproxy", "*"});  // (it's in this network)
        a.push_back(url + "/");
        const int rc = correr_con_tiempo(a, fs::temp_directory_path(), 20, out, 400000);
        json j = {{"ok", false}, {"abierto", true}, {"propio", propio}};
        const size_t i = out.rfind("\n[[");
        const int http = i == std::string::npos ? 0 : std::atoi(out.c_str() + i + 3);
        const std::string html = i == std::string::npos ? "" : out.substr(0, i);
        if (i != std::string::npos) j["ms"] = (int) std::lround(std::atof(out.c_str() + out.find(' ', i) + 1) * 1000);
        j["http"] = http;
        if (rc != 0 || http == 0) {
            j["error"] = rc == 6 ? "its address can't be found yet: it usually takes a few seconds" : rc == 28 ? "it takes too long to answer" : "it can't be reached (curl " + std::to_string(rc) + ")";
            j["html"] = Puerta::pagina();
            return j;
        }
        j["html"] = html;
        j["ok"] = http == 200 && contiene(html, "Key of the tunnel");
        if (!j["ok"].get<bool>()) j["error"] = http == 200 ? "that service shows a page of its own first: go through it and Cece's comes next" : "it answers " + std::to_string(http);
        return j;
    }

  private:
    void cerrar_ya() {
        fin_ = true;
        if (hilo_.joinable()) hilo_.join();
        std::lock_guard<std::mutex> l(mu_);
        puerta_.reset();
        abierto_ = false;
        url_.clear();
        error_.clear();
        clave_.borrar();
    }
    // Until it's closed: if ssh drops, it connects again (with the free services, the address may change).
    void vigilar(const fs::path & ssh, const std::vector<std::string> & args, const std::string & url_re, const std::string & url_fija, bool propio, bool internet) {
        int fallos = 0;
        bool alguna_vez = false;  // (it did open)
        const char * espera = std::getenv("CECE_PRUEBA_TUNEL_S");  // (tests)
        const auto tope = std::chrono::seconds(espera ? std::atoi(espera) : 60);
        const fs::path registro = carpeta_datos() / "registros" / "tunel.log";
        const std::regex re(url_re.empty() ? "$^" : url_re, std::regex::icase);
        const auto seguir = [&] { return !fin_ && !g_parar.load() && reloj::now() < cierre_; };
        while (seguir()) {
            if (!internet) { std::this_thread::sleep_for(std::chrono::milliseconds(200)); continue; }
            std::string err, t;
            ProcesoHijo p;
            bool listo = false;
            if (p.arrancar(ssh, args, registro, err)) {
                const auto empezo = reloj::now();
                while (seguir() && p.vivo()) {
                    // (connected, but without saying where: better to say it than «connecting» for ever)
                    if (!listo && reloj::now() - empezo > tope) { err = "it connected, but didn't say its address"; p.parar(); break; }
                    leer_archivo(registro, t);
                    // (the last one: they announce it when it changes)
                    std::string u;
                    for (auto it = std::sregex_iterator(t.begin(), t.end(), re); it != std::sregex_iterator(); ++it) {
                        const std::string x = it->str();
                        if (propio) u = url_fija;
                        else if (!contiene(x, "//admin.") && !contiene(x, "//dashboard.") && !contiene(x, "//console.") && !contiene(x, "//www.") && !contiene(x, "//docs.")) u = x;
                    }
                    if (!u.empty()) {
                        std::lock_guard<std::mutex> l(mu_);
                        url_ = u;
                        error_.clear();
                        listo = alguna_vez = true;
                        fallos = 0;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(listo ? 1000 : 200));
                }
            }
            if (!seguir()) break;
            leer_archivo(registro, t);
            ++fallos;
            {
                std::lock_guard<std::mutex> l(mu_);
                url_.clear();
                error_ = "ssh: " + (err.empty() ? motivo(t) : err);
                if (!propio && !alguna_vez) {
                    while (!error_.empty() && error_.back() == '.') error_.pop_back();
                    error_ += ". Try another of the services";
                }
            }
            if (fallos >= 5 || (!alguna_vez && err.empty() && contiene(t, "Permission denied"))) break;  // (it doesn't let it in: insisting won't change that)
            const auto hasta = reloj::now() + std::chrono::seconds(std::getenv("CECE_PRUEBA_SIN_ESPERA") ? 0 : std::min(60, 3 << fallos));
            while (seguir() && reloj::now() < hasta) std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        std::lock_guard<std::mutex> l(mu_);
        abierto_ = false;
        url_.clear();
        if (!fin_ && reloj::now() >= cierre_) error_ = "closed: its time was up";
        puerta_.reset();
        clave_.borrar();
    }
    // The last thing ssh said, without its debug lines.
    static std::string motivo(const std::string & t) {
        std::istringstream in(t);
        std::string r;
        for (std::string x; std::getline(in, x);) {
            x = recortar(x);
            if (!x.empty() && !empieza(x, "debug") && !empieza(x, "Transferred:") && !empieza(x, "Bytes per") && !contiene(x, "to the list of known hosts")) r = x;
        }
        return r.empty() ? "it closed without saying why" : cortar(r, 200);
    }

    std::mutex mu_orden_, mu_;
    Pedido pedido_;
    std::unique_ptr<Puerta> puerta_;
    ClaveDePaso clave_;
    std::thread hilo_;
    std::atomic<bool> fin_{true};
    bool abierto_ = false;
    std::string url_, error_, desde_;
    reloj::time_point cierre_{};
};

}  // namespace tunel
}  // namespace cece
