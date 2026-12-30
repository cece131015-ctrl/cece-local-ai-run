// mcp_cliente.hpp - 🔌 plugins made by others, inside cece: any MCP server (Model Context Protocol) that runs on this computer.
//
//   <data>/UserAndChats/mcp.json   {"mcpServers": {"name": {"command": "npx", "args": [...], "env": {...}, "disabled": false}}}
//
// It's the same format most programs use, so what a plugin's page says can be pasted as it is.  Each one is a process of its own that
// starts when it's needed, talks through its input and output, and ends with cece.  Its tools reach the agent as «plugin_mcp_<name>_<tool>».
#pragma once

#include "plugins.hpp"
#include "util.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#  include <csignal>
#  include <fcntl.h>
#  include <sys/wait.h>
#  include <unistd.h>
#  if defined(__linux__)
#    include <sys/prctl.h>
#  endif
#endif

namespace cece {

// A process that is written to and read line by line.
class ProcesoLineas {
  public:
    ~ProcesoLineas() { parar(); }
    bool arrancar(const std::vector<std::string> & args, const std::map<std::string, std::string> & env, const fs::path & registro, std::string & err) {
        std::error_code ec;
        fs::create_directories(registro.parent_path(), ec);
#if defined(_WIN32)
        // (npx, uvx… are .cmd files: Windows only runs them through cmd)
        std::vector<std::string> a = args;
        wchar_t donde[MAX_PATH * 2];
        const std::wstring prog = wide_de(args[0]);
        const bool exe = SearchPathW(nullptr, prog.c_str(), L".exe", MAX_PATH * 2, donde, nullptr) > 0 && termina(minus(utf8_de(donde)), ".exe");
        std::wstring linea;
        for (const auto & x : a) linea += (linea.empty() ? L"" : L" ") + citar(wide_de(x));
        if (!exe) {
            for (const auto & x : a) if (x.find_first_of("&|<>^%\"\r\n") != std::string::npos) { err = "that command has characters that Windows' cmd would misread"; return false; }
            linea = L"cmd.exe /d /s /c \"" + linea + L"\"";
        }
        SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
        HANDLE in_l = nullptr, in_e = nullptr, out_l = nullptr, out_e = nullptr;
        if (!CreatePipe(&in_l, &in_e, &sa, 0) || !CreatePipe(&out_l, &out_e, &sa, 0)) { err = "couldn't create the pipes"; return false; }
        SetHandleInformation(in_e, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(out_l, HANDLE_FLAG_INHERIT, 0);
        HANDLE log = CreateFileW(registro.wstring().c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        STARTUPINFOEXW sx{};
        sx.StartupInfo.cb = sizeof sx;
        sx.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        sx.StartupInfo.hStdInput = in_l;
        sx.StartupInfo.hStdOutput = out_e;
        sx.StartupInfo.hStdError = log;
        // (only these three: not the sockets of the server)
        HANDLE heredar[3] = {in_l, out_e, log};
        SIZE_T tam = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &tam);
        std::vector<char> attr(tam ? tam : 64);
        sx.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr.data());
        const bool con_lista = InitializeProcThreadAttributeList(sx.lpAttributeList, 1, 0, &tam) &&
                               UpdateProcThreadAttribute(sx.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, heredar, sizeof heredar, nullptr, nullptr);
        // Its own variables on top of the ones there are.
        std::map<std::wstring, std::wstring> todas;
        if (wchar_t * e = GetEnvironmentStringsW()) {
            for (const wchar_t * p = e; *p; p += wcslen(p) + 1)
                if (const wchar_t * i = wcschr(p + 1, L'=')) todas[std::wstring(p, i)] = i + 1;
            FreeEnvironmentStringsW(e);
        }
        for (const auto & [k, v] : env) todas[wide_de(k)] = wide_de(v);
        std::wstring bloque;
        for (const auto & [k, v] : todas) bloque += k + L"=" + v + L'\0';
        bloque += L'\0';
        job_ = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &li, sizeof li);
        PROCESS_INFORMATION pi{};
        const BOOL ok = CreateProcessW(nullptr, linea.data(), nullptr, nullptr, TRUE,
                                       CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | (con_lista ? EXTENDED_STARTUPINFO_PRESENT : 0),
                                       bloque.data(), nullptr, &sx.StartupInfo, &pi);
        if (con_lista) DeleteProcThreadAttributeList(sx.lpAttributeList);
        CloseHandle(in_l);
        CloseHandle(out_e);
        if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
        if (!ok) { CloseHandle(in_e); CloseHandle(out_l); CloseHandle(job_); job_ = nullptr; err = "couldn't start «" + args[0] + "»"; return false; }
        AssignProcessToJobObject(job_, pi.hProcess);
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        proc_ = pi.hProcess;
        escribe_ = in_e;
        lee_ = out_l;
#else
        int en[2], sal[2];
        if (pipe(en) != 0) { err = "couldn't create the pipes"; return false; }
        if (pipe(sal) != 0) { close(en[0]); close(en[1]); err = "couldn't create the pipes"; return false; }
        for (int f : {en[0], en[1], sal[0], sal[1]}) fcntl(f, F_SETFD, FD_CLOEXEC);
        // Everything ready before the fork.
        std::vector<std::string> ent;
        for (char ** e = environ; *e; ++e) {
            const std::string x = *e;
            if (!env.count(x.substr(0, x.find('=')))) ent.push_back(x);
        }
        for (const auto & [k, v] : env) ent.push_back(k + "=" + v);
        std::vector<char *> ev, av;
        for (auto & x : ent) ev.push_back(x.data());
        ev.push_back(nullptr);
        std::vector<std::string> a = args;
        if (a[0].find('/') == std::string::npos) {
            std::istringstream in(entorno("PATH"));
            for (std::string d; std::getline(in, d, ':');)
                if (!d.empty() && access((d + "/" + a[0]).c_str(), X_OK) == 0) { a[0] = d + "/" + a[0]; break; }
        }
        for (auto & x : a) av.push_back(x.data());
        av.push_back(nullptr);
        const int log = ::open(ruta_txt(registro).c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        pid_ = fork();
        if (pid_ == 0) {
#if defined(__linux__)
            prctl(PR_SET_PDEATHSIG, SIGTERM);
#endif
            setpgid(0, 0);
            dup2(en[0], 0);
            dup2(sal[1], 1);
            if (log >= 0) dup2(log, 2);
            execve(av[0], av.data(), ev.data());
            _exit(127);
        }
        close(en[0]);
        close(sal[1]);
        if (log >= 0) close(log);
        if (pid_ < 0) { close(en[1]); close(sal[0]); err = "couldn't start «" + args[0] + "»"; return false; }
        escribe_ = en[1];
        lee_ = sal[0];
#endif
        acabo_ = false;
        hilo_ = std::thread([this] { leer(); });
        return true;
    }
    bool escribir(const std::string & l) {
        const std::string t = l + "\n";
#if defined(_WIN32)
        for (size_t i = 0; i < t.size();) {
            DWORD n = 0;
            if (!escribe_ || !WriteFile(escribe_, t.data() + i, (DWORD) (t.size() - i), &n, nullptr)) return false;
            i += n;
        }
#else
        // (if it has closed, that this doesn't end cece: SIGPIPE is ignored)
        static const auto antes = std::signal(SIGPIPE, SIG_IGN);
        (void) antes;
        for (size_t i = 0; i < t.size();) {
            const ssize_t n = escribe_ >= 0 ? ::write(escribe_, t.data() + i, t.size() - i) : -1;
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return false;
            i += (size_t) n;
        }
#endif
        return true;
    }
    // The next line, or false if it doesn't come in time (or it ended).
    bool linea(std::string & l, int ms) {
        std::unique_lock<std::mutex> k(mu_);
        cv_.wait_for(k, std::chrono::milliseconds(ms), [&] { return !cola_.empty() || acabo_; });
        if (cola_.empty()) return false;
        l = std::move(cola_.front());
        cola_.pop_front();
        return true;
    }
    bool acabo() { std::lock_guard<std::mutex> l(mu_); return acabo_ && cola_.empty(); }
    void parar() {
#if defined(_WIN32)
        if (escribe_) { CloseHandle(escribe_); escribe_ = nullptr; }
        if (proc_ && WaitForSingleObject(proc_, 300) != WAIT_OBJECT_0 && job_) TerminateJobObject(job_, 1);
        if (job_) { CloseHandle(job_); job_ = nullptr; }
        if (hilo_.joinable()) hilo_.join();
        if (lee_) { CloseHandle(lee_); lee_ = nullptr; }
        if (proc_) { CloseHandle(proc_); proc_ = nullptr; }
#else
        if (escribe_ >= 0) { close(escribe_); escribe_ = -1; }
        if (pid_ > 0) {
            int st = 0;
            bool fin = false;
            for (int i = 0; i < 20 && !fin; ++i) {
                fin = waitpid(pid_, &st, WNOHANG) == pid_;
                if (!fin) { if (i == 5) kill(-pid_, SIGTERM); std::this_thread::sleep_for(std::chrono::milliseconds(50)); }
            }
            kill(-pid_, SIGKILL);  // (its children too)
            if (!fin) waitpid(pid_, &st, 0);
            pid_ = -1;
        }
        if (hilo_.joinable()) hilo_.join();
        if (lee_ >= 0) { close(lee_); lee_ = -1; }
#endif
    }

  private:
    void leer() {
        std::string resto;
        char b[8192];
        for (;;) {
#if defined(_WIN32)
            DWORD n = 0;
            if (!ReadFile(lee_, b, sizeof b, &n, nullptr) || n == 0) break;
#else
            const ssize_t n = ::read(lee_, b, sizeof b);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
#endif
            resto.append(b, (size_t) n);
            if (resto.size() > (64u << 20)) break;
            for (size_t i; (i = resto.find('\n')) != std::string::npos;) {
                std::lock_guard<std::mutex> l(mu_);
                cola_.push_back(recortar(resto.substr(0, i)));
                resto.erase(0, i + 1);
                cv_.notify_all();
            }
        }
        std::lock_guard<std::mutex> l(mu_);
        acabo_ = true;
        cv_.notify_all();
    }
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<std::string> cola_;
    bool acabo_ = true;
    std::thread hilo_;
#if defined(_WIN32)
    HANDLE proc_ = nullptr, job_ = nullptr, escribe_ = nullptr, lee_ = nullptr;
#else
    pid_t pid_ = -1;
    int escribe_ = -1, lee_ = -1;
#endif
};

struct HerramientaMCP {
    std::string servidor, nombre, descripcion, interno;  // interno: the name the model sees
    nlohmann::json esquema;
};

// Real plugins, in a version that has been looked at: with one click in the panel, or `cece plugins add browser`.
struct PluginConocido { const char * id, * nombre, * descripcion, * paquete, * de, * variable; };
inline const std::vector<PluginConocido> & plugins_conocidos() {
    static const std::vector<PluginConocido> v = {
        {"browser", "Browser", "Opens a browser of its own to visit pages, click, fill in forms and take screenshots.", "@playwright/mcp@0.0.88", "Microsoft", ""},
        {"chrome-devtools", "Chrome DevTools", "Inspects and debugs web pages: console, network, performance.", "chrome-devtools-mcp@1.17.0", "Google", ""},
        {"docs", "Library docs", "Up-to-date documentation of programming libraries (it sends what it looks up to context7.com).", "@upstash/context7-mcp@4.9.20", "Upstash", ""},
        {"memory", "Memory graph", "Keeps people, projects and how they relate, between conversations.", "@modelcontextprotocol/server-memory@2.2.4", "MCP project", ""},
        {"thinking", "Step-by-step thinking", "Breaks a hard problem into steps that can be revised.", "@modelcontextprotocol/server-sequential-thinking@2.2.2", "MCP project", ""},
        {"notion", "Notion", "Reads and writes your Notion pages (it needs a token of yours).", "@notionhq/notion-mcp-server@2.7.0", "Notion", "NOTION_TOKEN"},
    };
    return v;
}

class ClienteMCP {
  public:
    using json = nlohmann::json;
    static ClienteMCP & uno() { static ClienteMCP c; return c; }
    ~ClienteMCP() { parar(); }

    static fs::path archivo() { return carpeta_usuario() / "mcp.json"; }
    static json configuracion() {
        std::string t;
        json j = leer_archivo(archivo(), t) ? json::parse(t, nullptr, false) : json();
        if (!j.is_object()) j = json::object();
        if (!j.contains("mcpServers") || !j["mcpServers"].is_object()) j["mcpServers"] = json::object();
        return j;
    }
    static bool nombre_vale(const std::string & n) {
        if (n.empty() || n.size() > 32) return false;
        for (unsigned char c : n) if (!(std::isalnum(c) || c == '-' || c == '_')) return false;
        return true;
    }

    // Adds what was pasted: {"mcpServers": {...}}, {"name": {"command": …}} or a single {"command": …} with its name.  The names added.
    bool anadir(json j, const std::string & nombre, std::vector<std::string> & puestos, std::string & err) {
        if (j.is_object() && j.contains("mcpServers")) j = j["mcpServers"];
        if (j.is_object() && j.contains("command")) j = json({{nombre, j}});
        if (!j.is_object() || j.empty()) { err = "it has to be the JSON of an MCP server: {\"name\": {\"command\": \"npx\", \"args\": […]}}"; return false; }
        std::lock_guard<std::mutex> l(mu_);
        json c = configuracion();
        for (const auto & [n, x] : j.items()) {
            if (!nombre_vale(n)) { err = "the name can only have letters, digits, - and _"; return false; }
            if (x.is_object() && x.contains("url") && !x.contains("command")) { err = "that one is on the Internet: add it with npx and mcp-remote ({\"command\": \"npx\", \"args\": [\"-y\", \"mcp-remote\", \"its address\"]})"; return false; }
            if (!x.is_object() || !x.contains("command") || !x["command"].is_string() || x["command"].get<std::string>().empty()) { err = "«" + n + "» has no «command»"; return false; }
            json limpio = {{"command", x["command"]}, {"args", json::array()}, {"env", json::object()}};
            if (x.contains("args") && x["args"].is_array()) for (const auto & a : x["args"]) if (a.is_string()) limpio["args"].push_back(a);
            if (x.contains("env") && x["env"].is_object()) for (const auto & [k, v] : x["env"].items()) if (v.is_string()) limpio["env"][k] = v;
            c["mcpServers"][n] = limpio;
            puestos.push_back(n);
        }
        if (!guardar(c)) { err = "couldn't save it"; return false; }
        for (const auto & n : puestos) vivos_.erase(n);
        return true;
    }
    bool anadir_conocido(const std::string & id, const std::string & secreto, std::string & err) {
        for (const auto & p : plugins_conocidos()) {
            if (id != p.id) continue;
            json x = {{"command", "npx"}, {"args", {"-y", p.paquete}}};
            if (*p.variable) {
                if (recortar(secreto).empty()) { err = std::string("it needs ") + p.variable; return false; }
                x["env"] = {{p.variable, recortar(secreto)}};
            }
            std::vector<std::string> v;
            return anadir(json({{p.id, x}}), "", v, err);
        }
        err = "I don't know «" + id + "»";
        return false;
    }
    bool cambiar(const std::string & n, bool encendido) {
        std::lock_guard<std::mutex> l(mu_);
        json c = configuracion();
        if (!c["mcpServers"].contains(n)) return false;
        c["mcpServers"][n]["disabled"] = !encendido;
        if (!encendido) vivos_.erase(n);
        return guardar(c);
    }
    bool quitar(const std::string & n) {
        std::lock_guard<std::mutex> l(mu_);
        json c = configuracion();
        if (c["mcpServers"].erase(n) == 0) return false;
        vivos_.erase(n);
        return guardar(c);
    }

    // The tools of the ones that are on.  The ones it already knows (from last time) are given at once, and their servers start behind, all at the
    // same time: with five of them, one after another, «hello» had to wait for twelve seconds.  A new one is waited for (npx downloads it).
    std::vector<HerramientaMCP> herramientas() {
        const json c = configuracion();
        std::vector<std::pair<std::string, json>> van;
        for (const auto & [n, x] : c["mcpServers"].items()) if (!x.value("disabled", false)) van.push_back({n, x});
        std::vector<std::vector<HerramientaMCP>> de(van.size());
        std::vector<std::thread> esperan;
        const json sabidas = memo();
        for (size_t i = 0; i < van.size(); ++i) {
            const auto & [n, x] = van[i];
            const std::string firma = firma_de(x);
            {
                std::lock_guard<std::mutex> l(mu_);
                if (const auto it = vivos_.find(n); it != vivos_.end() && it->second->firma == firma && !it->second->proceso.acabo()) { de[i] = it->second->herramientas; continue; }
                if (const auto it = fallos_.find(n); it != fallos_.end() && it->second.firma == firma && std::chrono::steady_clock::now() - it->second.cuando < std::chrono::seconds(60)) continue;
            }
            if (sabidas.contains(n) && sabidas[n].is_object() && sabidas[n].value("firma", "") == huella(firma)) {
                for (const auto & t : sabidas[n].value("herramientas", json::array())) {
                    HerramientaMCP h;
                    h.servidor = n;
                    h.nombre = t.value("nombre", "");
                    h.interno = t.value("interno", "");
                    h.descripcion = t.value("descripcion", "");
                    h.esquema = t.contains("esquema") ? t["esquema"] : json::object();
                    if (!h.nombre.empty() && !h.interno.empty()) de[i].push_back(h);
                }
                if (!de[i].empty()) { por_detras(n, x); continue; }
            }
            esperan.emplace_back([this, &de, i, n = n, x = x] {
                std::string err;
                if (const auto s = conseguir(n, x, err)) de[i] = s->herramientas;
            });
        }
        for (auto & h : esperan) h.join();
        std::vector<HerramientaMCP> v;
        for (const auto & d : de) v.insert(v.end(), d.begin(), d.end());
        return v;
    }
    std::string ejecutar(const std::string & interno, const json & args) {
        const json c = configuracion();
        for (const auto & [n, x] : c["mcpServers"].items()) {
            if (x.value("disabled", false) || !empieza(interno, "mcp_" + n + "_")) continue;
            std::string err;
            const auto s = conseguir(n, x, err);
            if (!s) return "ERROR: the plugin «" + n + "» doesn't start: " + err;
            for (const auto & h : s->herramientas) {
                if (h.interno != interno) continue;
                json r;
                if (!s->pedir("tools/call", {{"name", h.nombre}, {"arguments", args}}, 300, r, err)) {
                    if (s->proceso.acabo()) { std::lock_guard<std::mutex> l(mu_); vivos_.erase(n); }
                    return "ERROR: " + n + ": " + err;
                }
                std::string t;
                if (r.contains("content") && r["content"].is_array())
                    for (const auto & y : r["content"]) {
                        if (!y.is_object()) continue;
                        const std::string tipo = y.value("type", "");
                        const std::string z = tipo == "text" ? y.value("text", "") : tipo == "resource" && y.contains("resource") && y["resource"].is_object() ? y["resource"].value("text", "") : "[" + tipo + "]";
                        t += (t.empty() ? "" : "\n") + z;
                    }
                else if (r.contains("structuredContent")) t = r["structuredContent"].dump();
                if (t.size() > 24000) t = cortar_utf8(t, 24000) + "\n[… trimmed]";
                return (r.value("isError", false) ? "ERROR: " : "") + (t.empty() ? "(nothing)" : t);
            }
        }
        return "ERROR: there's no plugin with the tool «" + interno + "»";
    }

    // For the panel: every server, and how it is.  `probar`: starting the ones that are on.
    json estado(bool probar) {
        json a = json::array();
        const json c = configuracion();
        for (const auto & [n, x] : c["mcpServers"].items()) {
            const bool si = !x.value("disabled", false);
            std::string orden = x.value("command", ""), err;
            if (x.contains("args")) for (const auto & y : x["args"]) if (y.is_string()) orden += " " + y.get<std::string>();
            json h = json::array();
            if (si && probar) { if (const auto s = conseguir(n, x, err)) for (const auto & t : s->herramientas) h.push_back({{"nombre", t.nombre}, {"descripcion", t.descripcion}}); }
            a.push_back({{"nombre", n}, {"orden", orden}, {"activo", si}, {"herramientas", h}, {"error", err}});
        }
        return a;
    }
    void parar() {
        cerrando_ = true;
        std::vector<std::thread> t;
        { std::lock_guard<std::mutex> l(mu_detras_); t.swap(detras_); }
        for (auto & h : t) h.join();
        cerrando_ = false;
        std::lock_guard<std::mutex> l(mu_);
        vivos_.clear();
    }

  private:
    struct Servidor {
        ProcesoLineas proceso;
        std::vector<HerramientaMCP> herramientas;
        std::string firma;
        std::mutex mu;
        int id = 0;
        const std::atomic<bool> * cerrando = nullptr;
        bool pedir(const std::string & metodo, const json & params, int segundos, json & r, std::string & err) {
            std::lock_guard<std::mutex> l(mu);
            const int yo = ++id;
            if (!proceso.escribir(json({{"jsonrpc", "2.0"}, {"id", yo}, {"method", metodo}, {"params", params}}).dump(-1, ' ', false, json::error_handler_t::replace))) { err = "it closed"; return false; }
            const auto fin = std::chrono::steady_clock::now() + std::chrono::seconds(segundos);
            std::string t;
            while (std::chrono::steady_clock::now() < fin && !hay_que_parar() && !(cerrando && cerrando->load())) {
                if (!proceso.linea(t, 200)) {
                    if (proceso.acabo()) { err = "it closed"; return false; }
                    continue;
                }
                const json j = json::parse(t, nullptr, false);
                if (!j.is_object()) continue;  // (some write other things: they don't count)
                if (j.contains("method")) {    // it asks us something: only «ping» is known here
                    if (j.contains("id")) proceso.escribir((j["method"] == "ping" ? json({{"jsonrpc", "2.0"}, {"id", j["id"]}, {"result", json::object()}})
                                                                                  : json({{"jsonrpc", "2.0"}, {"id", j["id"]}, {"error", {{"code", -32601}, {"message", "not supported"}}}})).dump());
                    continue;
                }
                if (!j.contains("id") || j["id"] != yo) continue;
                if (j.contains("error")) { err = j["error"].is_object() ? j["error"].value("message", "error") : "error"; return false; }
                r = j.contains("result") ? j["result"] : json::object();
                return true;
            }
            err = "it took too long";
            return false;
        }
    };
    static std::string cortar_utf8(const std::string & s, size_t n) {
        while (n > 0 && ((unsigned char) s[n] & 0xC0) == 0x80) --n;
        return s.substr(0, n);
    }
    static bool guardar(const json & c) {
        if (!escribir_archivo(archivo(), c.dump(2))) return false;
#if !defined(_WIN32)
        std::error_code ec;
        fs::permissions(archivo(), fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);  // (it may have tokens)
#endif
        return true;
    }

    static std::string firma_de(const json & x) { return x.value("command", "") + x.value("args", json::array()).dump() + x.value("env", json::object()).dump(); }
    static std::string huella(const std::string & firma) {  // (what's kept is this: the signature may have tokens)
        uint64_t h = 1469598103934665603ull;
        for (unsigned char c : firma) h = (h ^ c) * 1099511628211ull;
        char t[24];
        std::snprintf(t, sizeof t, "%016llx", (unsigned long long) h);
        return t;
    }
    // 🔌 The tools of each server, as they were last time.
    static fs::path archivo_memo() { return carpeta_datos() / "mcp-herramientas.json"; }
    static json memo() {
        std::string t;
        const json j = leer_archivo(archivo_memo(), t) ? json::parse(t, nullptr, false) : json::object();
        return j.is_object() ? j : json::object();
    }
    void apuntar(const std::string & n, const std::string & firma, const std::vector<HerramientaMCP> & hs) {
        json a = json::array();
        for (const auto & h : hs) a.push_back({{"nombre", h.nombre}, {"interno", h.interno}, {"descripcion", h.descripcion}, {"esquema", h.esquema}});
        const json suyo = {{"firma", huella(firma)}, {"herramientas", a}};
        static std::mutex mu;
        std::lock_guard<std::mutex> l(mu);
        json j = memo();
        if (j.contains(n) && j[n] == suyo) return;
        j[n] = suyo;
        (void) escribir_archivo(archivo_memo(), j.dump(-1, ' ', false, json::error_handler_t::replace));
    }
    void por_detras(const std::string & n, const json & x) {
        std::lock_guard<std::mutex> l(mu_detras_);
        if (cerrando_ || !arrancando_.insert(n).second) return;
        detras_.emplace_back([this, n, x] {
            std::string err;
            (void) conseguir(n, x, err);
            std::lock_guard<std::mutex> l2(mu_detras_);
            arrancando_.erase(n);
        });
    }

    std::shared_ptr<Servidor> conseguir(const std::string & n, const json & x, std::string & err) {
        const std::string firma = firma_de(x);
        std::shared_ptr<std::mutex> turno;
        {
            std::lock_guard<std::mutex> l(mu_);
            if (const auto it = vivos_.find(n); it != vivos_.end() && it->second->firma == firma && !it->second->proceso.acabo()) return it->second;
            if (const auto it = fallos_.find(n); it != fallos_.end() && it->second.firma == firma && std::chrono::steady_clock::now() - it->second.cuando < std::chrono::seconds(60)) { err = it->second.que; return nullptr; }
            auto & t = turnos_[n];
            if (!t) t = std::make_shared<std::mutex>();
            turno = t;
        }
        std::lock_guard<std::mutex> lt(*turno);  // (one start at a time for each)
        {
            std::lock_guard<std::mutex> l(mu_);
            if (const auto it = vivos_.find(n); it != vivos_.end() && it->second->firma == firma && !it->second->proceso.acabo()) return it->second;
        }
        auto s = std::make_shared<Servidor>();
        s->firma = firma;
        s->cerrando = &cerrando_;
        std::vector<std::string> args = {x.value("command", "")};
        for (const auto & a : x.value("args", json::array())) if (a.is_string()) args.push_back(a.get<std::string>());
        std::map<std::string, std::string> env;
        const json entorno_suyo = x.value("env", json::object());
        for (const auto & [k, v] : entorno_suyo.items()) if (v.is_string()) env[k] = v.get<std::string>();
        const fs::path registro = carpeta_datos() / "registros" / ("mcp-" + n + ".log");
        json r;
        bool ok = s->proceso.arrancar(args, env, registro, err) &&
                  s->pedir("initialize", {{"protocolVersion", "2025-06-18"}, {"capabilities", json::object()}, {"clientInfo", {{"name", "cece"}, {"version", "1"}}}}, 180, r, err);
        if (ok) {
            s->proceso.escribir(R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
            json pag = json::object();
            for (int i = 0; i < 20 && ok; ++i) {
                ok = s->pedir("tools/list", pag, 60, r, err);
                if (!ok) break;
                for (const auto & t : r.value("tools", json::array())) {
                    if (!t.is_object() || !t.contains("name") || !t["name"].is_string()) continue;
                    HerramientaMCP h;
                    h.servidor = n;
                    h.nombre = t["name"].get<std::string>();
                    h.descripcion = t.contains("description") && t["description"].is_string() ? t["description"].get<std::string>() : "";
                    if (h.descripcion.size() > 600) h.descripcion = cortar_utf8(h.descripcion, 600) + "…";
                    h.interno = "mcp_" + n + "_";
                    for (unsigned char ch : h.nombre) h.interno += std::isalnum(ch) || ch == '_' || ch == '-' ? (char) ch : '_';
                    h.esquema = t.contains("inputSchema") && t["inputSchema"].is_object() ? t["inputSchema"] : json({{"type", "object"}, {"properties", json::object()}});
                    s->herramientas.push_back(h);
                }
                if (!r.contains("nextCursor") || !r["nextCursor"].is_string()) break;
                pag = {{"cursor", r["nextCursor"]}};
            }
        }
        if (!ok) {
            std::string t;
            if (leer_archivo(registro, t) && !recortar(t).empty()) { t = recortar(t); err += ": " + (t.size() > 300 ? "…" + t.substr(t.size() - 300) : t); }
            if (s->proceso.acabo() && args[0] == "npx" && recortar(t).empty()) err = "npx isn't installed: install Node.js (nodejs.org)";
        }
        std::lock_guard<std::mutex> l(mu_);
        if (!ok) { fallos_[n] = {firma, err, std::chrono::steady_clock::now()}; return nullptr; }
        fallos_.erase(n);
        apuntar(n, firma, s->herramientas);
        vivos_[n] = s;
        return s;
    }
    struct Fallo { std::string firma, que; std::chrono::steady_clock::time_point cuando; };
    std::mutex mu_;
    std::map<std::string, std::shared_ptr<Servidor>> vivos_;
    std::map<std::string, std::shared_ptr<std::mutex>> turnos_;
    std::map<std::string, Fallo> fallos_;
    std::atomic<bool> cerrando_{false};
    std::mutex mu_detras_;
    std::vector<std::thread> detras_;
    std::set<std::string> arrancando_;
};

}  // namespace cece
