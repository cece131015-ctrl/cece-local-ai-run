// agentes.hpp - 🤖 inteligencia del sistema: agentes especializados (cada uno con su modelo, sus instrucciones y sus
// herramientas), un router que elige el modelo según la tarea y las herramientas para trabajar con código y archivos.
//
//   <datos>/UserAndChats/agentes.json   los agentes, las reglas del router y la carpeta de trabajo
//
// Las herramientas de archivos solo ven la carpeta de trabajo (por defecto UserAndChats/projects).  Ejecutar código o
// escribir archivos pide permiso en el panel, salvo que el agente lo tenga como «aprobar»: "auto".
#pragma once

#include "api_ia.hpp"
#include "chats.hpp"
#include "mcp_cliente.hpp"
#include "memoria.hpp"
#include "plugins.hpp"
#include "rag.hpp"

#include <optional>
#include <regex>

#if !defined(_WIN32)
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace cece {

struct EmisorSSE;

struct Agente {
    std::string nombre, descripcion, modelo = "auto", sistema, nivel;
    std::vector<std::string> herramientas;
    bool aprobar_auto = false;
};

struct ConversacionAgente {
    std::string agente, modelo, nivel, sistema;
    bool sin_manos = false;  // 🛡 llega de fuera, sin permiso para controlar el equipo: ni navegador, ni pantalla, ni aplicaciones
    std::string quien;  // ☁️ qué IA contestó, si no fue la elegida
    int profundidad = 0;
    double tok_s = 0;
    int tokens = 0, usados = 0, pasos = 0;
    uint32_t contexto = 0;
    bool aprobar_auto = false;
    bool por_voz = false;  // 🎤 le hablan y su respuesta se lee en voz alta
    bool vivo = false;  // 🎥 sesión en directo: ve la pantalla desde el primer momento
    bool web = false;  // 🌐 puede usar internet por su cuenta (el chat del panel y del móvil)
    std::string acceso;  // 🔐 «leer» (no cambia nada), «preguntar» o «libre» (no pregunta)
    std::shared_ptr<nlohmann::ordered_json> tareas;  // ✅ su lista de tareas (la enseña el panel)
    EmisorSSE * emisor = nullptr;
    std::shared_ptr<std::set<std::string>> permisos;  // herramientas con «sí a todas» en esta conversación
    std::vector<DatoMemoria> memoria;  // 🧠 lo que se sabe de quien habla (va lo que pueda ver el modelo que conteste)
    std::string chat;                  // el id de su conversación
    std::string pregunta;              // lo último que se le ha dicho (para elegir qué memoria va)
    bool local = false;                // contestó un modelo de este equipo
    bool solo_local = false;           // 🔒 lo pide un modelo de este equipo: no puede acabar en una empresa
    std::shared_ptr<PeticionIA> ultima;               // 🏷 la última petición, con lo que respondió (para el título)
};

// ------------------------------------------------------------------ herramientas del programa
struct InfoHerramienta {
    const char * nombre, * descripcion;
    const char * parametros;  // JSON Schema
    bool permiso;             // pide permiso en el panel
};

inline const std::vector<InfoHerramienta> & herramientas_programa() {
    static const std::vector<InfoHerramienta> v = {
        {"ejecutar_codigo", "Runs code and returns its output (stdout+stderr). Languages: python, javascript, bash, powershell. The working "
                            "directory is the agent workspace.",
         R"J({"type":"object","properties":{"lenguaje":{"type":"string","enum":["python","javascript","bash","powershell"]},"codigo":{"type":"string"}},"required":["lenguaje","codigo"]})J",
         true},
        {"leer_archivo", "Reads a text file from the workspace.",
         R"J({"type":"object","properties":{"ruta":{"type":"string","description":"path relative to the workspace"}},"required":["ruta"]})J", false},
        {"ver_archivo", "Shows you an image or a video of the workspace, so that you see it (a video: frames of it, each with its time).",
         R"J({"type":"object","properties":{"ruta":{"type":"string","description":"path relative to the workspace"},"desde":{"type":"number","description":"for a video, to look closer: from this second"},"hasta":{"type":"number","description":"up to this second"}},"required":["ruta"]})J", false},
        {"escribir_archivo", "Writes (creates or replaces) a text file in the workspace.",
         R"J({"type":"object","properties":{"ruta":{"type":"string"},"contenido":{"type":"string"}},"required":["ruta","contenido"]})J", true},
        {"editar_archivo", "Changes a piece of a file of the workspace: replaces the exact text «buscar» with «poner». Better than writing the whole file again.",
         R"J({"type":"object","properties":{"ruta":{"type":"string"},"buscar":{"type":"string","description":"the exact text that is there now, with enough lines to be the only one"},"poner":{"type":"string"},"todas":{"type":"boolean","description":"change every occurrence"}},"required":["ruta","buscar","poner"]})J", true},
        {"tareas", "Your to-do list for this work: the user sees it. Send the whole list every time it changes. For work with three or more steps; keep one step «en_curso» and mark each one «hecha» as soon as it's done.",
         R"J({"type":"object","properties":{"tareas":{"type":"array","items":{"type":"object","properties":{"texto":{"type":"string"},"estado":{"type":"string","enum":["pendiente","en_curso","hecha"]}},"required":["texto","estado"]}}},"required":["tareas"]})J", false},
        {"buscar_chats", "Searches the user's earlier conversations with you, to answer about work done before.",
         R"J({"type":"object","properties":{"texto":{"type":"string","description":"a few words that were said"}},"required":["texto"]})J", false},
        {"listar_archivos", "Lists files and folders in the workspace.",
         R"J({"type":"object","properties":{"ruta":{"type":"string","description":"folder relative to the workspace (empty: the root)"}}})J", false},
        {"buscar_en_archivos", "Searches text in the workspace files; returns matching lines with file and line number.",
         R"J({"type":"object","properties":{"texto":{"type":"string"},"ruta":{"type":"string"}},"required":["texto"]})J", false},
        {"buscar_documentos", "Searches the user's local documents (RAG) and returns the most relevant fragments.",
         R"J({"type":"object","properties":{"consulta":{"type":"string"},"cuantos":{"type":"integer"}},"required":["consulta"]})J", false},
        {"recordar", "Saves a fact in the user's long-term memory (shared by all chats and models).",
         R"J({"type":"object","properties":{"dato":{"type":"string"}},"required":["dato"]})J", false},
        {"buscar_web", "Searches the internet and returns titles, addresses and summaries. For news, prices, weather, sport, versions, people or any fact "
                       "that may have changed or that you aren't sure about.",
         R"J({"type":"object","properties":{"consulta":{"type":"string","description":"what to search, in a few words"},"cuantos":{"type":"integer","description":"how many results (6)"}},"required":["consulta"]})J", false},
        {"leer_web", "Opens a web page (or a PDF) from the internet and returns its text and the addresses of its images.",
         R"J({"type":"object","properties":{"url":{"type":"string","description":"https://…"},"desde":{"type":"integer","description":"character to go on from, if the page was long"}},"required":["url"]})J", false},
        {"ver_imagen", "Downloads an image from the internet so that you can look at it (and shows it to the user).",
         R"J({"type":"object","properties":{"url":{"type":"string","description":"address of the image"}},"required":["url"]})J", false},
        {"mini_agentes", "For heavy work with two or more independent parts (looking into several things, reading many files, writing separate files, checking your work): creates helpers like you that do one part each, "
                         "at the same time when it's possible, and brings you their answers. They don't see this conversation: give each one everything it needs. Don't use it for small things.",
         R"J({"type":"object","properties":{"tareas":{"type":"array","description":"one per helper, six at most","items":{"type":"object","properties":{"nombre":{"type":"string","description":"two or three words"},"tarea":{"type":"string","description":"what to do, with all the details, paths and what to answer"}},"required":["nombre","tarea"]}}},"required":["tareas"]})J", false},
        {"usar_skill", "Skills are instructions written by experts for specific tasks, installed by the user. Reads one by its «nombre» (then follow it), or looks for one with «buscar».",
         R"J({"type":"object","properties":{"nombre":{"type":"string","description":"the skill to read"},"buscar":{"type":"string","description":"to look for one: a few words in English"},"archivo":{"type":"string","description":"to read one of its other files"}}})J", false},
        {"delegar", "Gives a sub-task to another specialised agent and returns its answer.",
         R"J({"type":"object","properties":{"agente":{"type":"string"},"tarea":{"type":"string"}},"required":["agente","tarea"]})J", false},
    };
    return v;
}

// 📚 ¿Hay alguna skill encendida, de las que traen los plugins de GitHub?
inline bool hay_skills() {
    if (!repos::hay()) return false;
    std::string err;
    const auto r = repos::recetas("recetas.lista", {{"max", 0}}, err);
    return r.is_object() && r.value("total", 0) > 0;
}

inline const InfoHerramienta * info_herramienta(const std::string & n) {
    for (const auto & h : herramientas_programa()) if (n == h.nombre) return &h;
    return nullptr;
}

// 📁 La carpeta de trabajo de esta conversación, si eligió una (cada petición va en su hilo).
inline thread_local fs::path g_espacio_hilo;
struct EnCarpeta {
    explicit EnCarpeta(const std::string & c) : antes_(g_espacio_hilo) {
        std::error_code ec;
        if (!c.empty() && fs::is_directory(ruta(c), ec)) g_espacio_hilo = fs::weakly_canonical(ruta(c), ec);
    }
    ~EnCarpeta() { g_espacio_hilo = antes_; }
    fs::path antes_;
};

// 📁 Una carpeta por proyecto dentro de projects, con el nombre de lo que se pide: «hazme un juego de naves» → juego-de-naves.
// Si no es algo nuevo y se nombra un proyecto que ya está («mejora el juego de naves»), ese.
inline fs::path proyecto_para(const std::string & texto) {
    static const std::set<std::string> sobran = {"haz", "hazme", "hazlo", "haceme", "crea", "creame", "crear", "hacer", "programa", "programame", "construye", "genera", "generame", "escribe", "escribeme", "quiero", "necesito",
        "que", "me", "hagas", "crees", "un", "una", "unos", "unas", "el", "la", "los", "las", "de", "en", "con", "por", "favor", "porfa", "hola", "cece", "puedes", "make", "create", "build", "write", "a", "an", "the", "please", "can", "you", "i", "want", "new", "nuevo", "nueva"};
    static const std::set<std::string> de_hacer = {"haz", "hazme", "haceme", "crea", "creame", "crear", "hacer", "programa", "programame", "construye", "genera", "generame", "hagas", "crees", "make", "create", "build", "new", "nuevo", "nueva"};
    const fs::path base = carpeta_proyectos();
    std::vector<std::string> palabras;
    std::istringstream in(slug(cortar(texto, 600), 600));
    for (std::string x; std::getline(in, x, '-');) if (!x.empty()) palabras.push_back(x);
    bool nuevo = false;
    for (size_t i = 0; i < palabras.size() && i < 8; ++i) nuevo = nuevo || de_hacer.count(palabras[i]) > 0;
    std::string junto = "-";
    for (const auto & p : palabras) junto += p + "-";
    std::error_code ec;
    if (!nuevo) {
        std::string mejor;
        for (fs::directory_iterator it(base, ec), fin; !ec && it != fin; it.increment(ec)) {
            std::error_code e2;
            const std::string n = ruta_txt(it->path().filename()), s = slug(n, 200);
            if (it->is_directory(e2) && s.size() >= 4 && contiene(junto, "-" + s + "-") && s.size() > slug(mejor, 200).size()) mejor = n;
        }
        if (!mejor.empty()) return base / ruta(mejor);
    }
    size_t i = 0;
    while (i < palabras.size() && sobran.count(palabras[i])) ++i;
    std::string n;
    // (hasta donde empiezan los detalles: «un juego de naves en HTML que…» → juego-de-naves)
    static const std::set<std::string> detalles = {"en", "que", "con", "por", "para", "y", "donde", "usando", "sin", "in", "that", "with", "for", "and", "using", "where", "without", "please"};
    for (int k = 0; i < palabras.size() && !detalles.count(palabras[i]) && k < 6 && n.size() + palabras[i].size() < 40; ++i, ++k) n += (n.empty() ? "" : "-") + palabras[i];
    static const std::set<std::string> de_windows = {"con", "prn", "aux", "nul"};
    if (n.empty() || de_windows.count(n) || std::regex_match(n, std::regex("(com|lpt)[0-9]"))) n = "project-" + (n.empty() ? ahora("%Y%m%d-%H%M") : n);
    fs::path p = base / ruta(n);
    for (int k = 2; fs::exists(p, ec) && k < 1000; ++k) p = base / ruta(n + "-" + std::to_string(k));
    return p;
}
// La crea y, si al final no se guardó nada en ella, la quita.
struct ProyectoNuevo {
    explicit ProyectoNuevo(const std::string & texto) : p(proyecto_para(texto)) { std::error_code ec; fs::create_directories(p, ec); }
    ProyectoNuevo(const ProyectoNuevo &) = delete;
    ProyectoNuevo & operator=(const ProyectoNuevo &) = delete;
    ~ProyectoNuevo() { std::error_code ec; if (!usado()) fs::remove(p, ec); }  // (remove solo borra una carpeta vacía)
    bool usado() const { std::error_code ec; return fs::is_directory(p, ec) && !fs::is_empty(p, ec); }
    fs::path p;
};

inline fs::path carpeta_espacio() {
    if (!g_espacio_hilo.empty()) return g_espacio_hilo;
    std::string t;
    jsonv j = leer_archivo(carpeta_usuario() / "agentes.json", t) ? jsonv::parse(t, nullptr, false) : jsonv();
    fs::path p = j.is_object() && j.contains("espacio") && j["espacio"].is_string() && !j["espacio"].get<std::string>().empty()
                     ? ruta(j["espacio"].get<std::string>())
                     : carpeta_proyectos();
    std::error_code ec;
    fs::create_directories(p, ec);
    return fs::weakly_canonical(p, ec);
}

// Una ruta dentro de la carpeta de trabajo (nada de salirse con «..» ni con rutas absolutas a otro sitio).
inline bool ruta_en_espacio(const std::string & rel, fs::path & out) {
    const fs::path base = carpeta_espacio();
    std::error_code ec;
    fs::path p = rel.empty() ? base : fs::weakly_canonical(base / ruta(rel), ec);
    if (ec) return false;
    const std::string b = ruta_txt(base), x = ruta_txt(p);
    if (x != b && !empieza(x, b + "/") && !empieza(x, b + "\\")) return false;
    out = p;
    return true;
}

// Lanza un programa con un tiempo máximo y recoge su salida (stdout y stderr juntos, hasta `max_bytes`).
inline int correr_con_tiempo(const std::vector<std::string> & args, const fs::path & dir, int segundos, std::string & salida,
                             size_t max_bytes = 16000) {
    salida.clear();
#if defined(_WIN32)
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE lee = nullptr, escribe = nullptr;
    if (!CreatePipe(&lee, &escribe, &sa, 0)) return -1;
    SetHandleInformation(lee, HANDLE_FLAG_INHERIT, 0);
    std::wstring linea;
    for (const auto & a : args) linea += (linea.empty() ? L"" : L" ") + citar(wide_de(a));
    SetEnvironmentVariableW(L"PYTHONUTF8", L"1");  // (Python escribe en UTF-8 aunque la salida no sea una consola)
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = escribe;
    // La entrada, vacía (como /dev/null): un programa que espera una tecla no se queda con la terminal del usuario.
    HANDLE nada = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    si.hStdInput = nada != INVALID_HANDLE_VALUE ? nada : GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi{};
    const std::wstring wdir = dir.wstring();
    // En un «job»: al cortar por tiempo o con Ctrl+C se cortan también sus hijos (como el grupo de procesos en Linux y
    // macOS).  Sin «matar al cerrar»: lo que se deja en segundo plano a propósito sigue vivo.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (!CreateProcessW(nullptr, linea.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, wdir.c_str(), &si, &pi)) {
        CloseHandle(lee);
        CloseHandle(escribe);
        if (nada != INVALID_HANDLE_VALUE) CloseHandle(nada);
        if (job) CloseHandle(job);
        return -1;
    }
    if (job) AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(escribe);
    if (nada != INVALID_HANDLE_VALUE) CloseHandle(nada);
    const auto fin = std::chrono::steady_clock::now() + std::chrono::seconds(segundos);
    char b[4096];
    bool tiempo = false;
    for (;;) {
        DWORD hay = 0;
        if (PeekNamedPipe(lee, nullptr, 0, nullptr, &hay, nullptr) && hay > 0) {
            DWORD n = 0;
            if (ReadFile(lee, b, std::min<DWORD>(hay, sizeof b), &n, nullptr) && n > 0 && salida.size() < max_bytes) salida.append(b, n);
            if (std::chrono::steady_clock::now() <= fin && !g_parar.load()) continue;
        }
        if (WaitForSingleObject(pi.hProcess, 50) == WAIT_OBJECT_0) {
            DWORD n = 0;
            while (PeekNamedPipe(lee, nullptr, 0, nullptr, &hay, nullptr) && hay > 0 && ReadFile(lee, b, std::min<DWORD>(hay, sizeof b), &n, nullptr) && n > 0)
                if (salida.size() < max_bytes) salida.append(b, n);
            break;
        }
        if (std::chrono::steady_clock::now() > fin || g_parar.load()) {
            if (!job || !TerminateJobObject(job, 124)) TerminateProcess(pi.hProcess, 124);
            tiempo = !g_parar.load();
            break;
        }
    }
    DWORD codigo = 1;
    GetExitCodeProcess(pi.hProcess, &codigo);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(lee);
    if (job) CloseHandle(job);
    if (tiempo) salida += "\n[cut: it was over " + std::to_string(segundos) + " s]";
    return tiempo ? 124 : (int) codigo;
#else
    int tubo[2];
    if (pipe(tubo) != 0) return -1;
    for (int t : tubo) fcntl(t, F_SETFD, FD_CLOEXEC);  // (lo que se deja en segundo plano no se queda con él: si no, aquí se esperaría a que acabe)
    posix_spawn_file_actions_t acc;
    posix_spawn_file_actions_init(&acc);
    posix_spawn_file_actions_adddup2(&acc, tubo[1], 1);
    posix_spawn_file_actions_adddup2(&acc, tubo[1], 2);
    posix_spawn_file_actions_addclose(&acc, tubo[0]);
    posix_spawn_file_actions_addopen(&acc, 0, "/dev/null", O_RDONLY, 0);
    // El directorio de trabajo: se cambia en el hijo con «cd» de sh (posix_spawn_file_actions_addchdir no está en todos).
    std::vector<std::string> sh_args = {"/bin/sh", "-c", "cd \"$0\" && exec \"$@\"", ruta_txt(dir)};
    for (const auto & a : args) sh_args.push_back(a);
    std::vector<char *> av2;
    for (auto & a : sh_args) av2.push_back(const_cast<char *>(a.c_str()));
    av2.push_back(nullptr);
    pid_t pid = 0;
    posix_spawnattr_t at;
    posix_spawnattr_init(&at);
    posix_spawnattr_setflags(&at, POSIX_SPAWN_SETPGROUP);  // su propio grupo: al cortarlo se cortan también sus hijos
    posix_spawnattr_setpgroup(&at, 0);
    const int e = posix_spawn(&pid, "/bin/sh", &acc, &at, av2.data(), environ);
    posix_spawn_file_actions_destroy(&acc);
    posix_spawnattr_destroy(&at);
    close(tubo[1]);
    if (e != 0) { close(tubo[0]); return -1; }
    const auto fin = std::chrono::steady_clock::now() + std::chrono::seconds(segundos);
    bool tiempo = false;
    char b[4096];
    for (;;) {
        // (el tiempo y Ctrl+C se miran siempre, también con un programa que no para de escribir)
        if (std::chrono::steady_clock::now() >= fin || g_parar.load()) { kill(-pid, SIGKILL); tiempo = !g_parar.load(); break; }
        const int ms = (int) std::max<int64_t>(0, std::chrono::duration_cast<std::chrono::milliseconds>(fin - std::chrono::steady_clock::now()).count());
        pollfd pf{tubo[0], POLLIN, 0};
        const int r = poll(&pf, 1, std::min(ms, 200));
        if (r > 0) {
            const ssize_t n = read(tubo[0], b, sizeof b);
            if (n <= 0) break;
            if (salida.size() < max_bytes) salida.append(b, (size_t) n);
        }
    }
    close(tubo[0]);
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    if (tiempo) salida += "\n[cut: it was over " + std::to_string(segundos) + " s]";
    return tiempo ? 124 : (WIFEXITED(st) ? WEXITSTATUS(st) : 128);
#endif
}

inline std::string herramienta_local(const std::string & nombre, const jsonv & a) {
    try {
        if (nombre == "usar_skill") return repos::usar(nlohmann::json::parse(a.dump()));
        if (nombre == "ejecutar_codigo") {
            const std::string len = minus(a.value("lenguaje", "python")), cod = a.value("codigo", "");
            if (cod.empty()) return "ERROR: the code is missing.";
            const fs::path dir = carpeta_espacio();
            std::string ext, prog;
            std::vector<std::string> args;
            if (len == "python" || len == "py") { ext = ".py"; prog = "python3"; }
            else if (len == "javascript" || len == "js" || len == "node") { ext = ".js"; prog = "node"; }
            else if (len == "bash" || len == "sh" || len == "shell") { ext = ".sh"; prog = "bash"; }
            else if (len == "powershell" || len == "ps1") { ext = ".ps1"; prog = "pwsh"; }
            else return "ERROR: unsupported language: " + len;
#if defined(_WIN32)
            if (prog == "python3") prog = "python";
            if (prog == "bash") { ext = ".ps1"; prog = "powershell"; }
#endif
            const fs::path f = dir / (".cece_" + id_aleatorio("", 8) + ext);
            std::string fuente = cod;
            // PowerShell de Windows lee los .ps1 sin BOM como ANSI y escribe en la página de códigos de la consola:
            // con BOM y salida en UTF-8, los acentos van bien.
            if (ext == ".ps1") fuente = "\xEF\xBB\xBF[Console]::OutputEncoding=[Text.Encoding]::UTF8\n" + cod;
            if (!escribir_archivo(f, fuente)) return "ERROR: couldn't write the code";
            if (prog == "powershell" || prog == "pwsh") args = {prog, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", ruta_txt(f)};
            else args = {prog, ruta_txt(f)};
            std::string out;
            int rc = correr_con_tiempo(args, dir, 60, out);
            if (rc == -1 && prog == "pwsh") rc = correr_con_tiempo({"powershell", "-NoProfile", "-File", ruta_txt(f)}, dir, 60, out);
            std::error_code ec;
            fs::remove(f, ec);
            if (rc == -1) return "ERROR: I can't find «" + prog + "» on this computer.";
            return "exit code " + std::to_string(rc) + "\n" + (out.empty() ? "(no output)" : out);
        }
        if (nombre == "leer_archivo") {
            fs::path p;
            if (!ruta_en_espacio(a.value("ruta", ""), p)) return "ERROR: that path is outside the work folder.";
            std::string t;
            if (!leer_archivo(p, t)) return "ERROR: it doesn't exist or can't be read.";
            if (t.substr(0, 1024).find('\0') != std::string::npos) return "ERROR: it isn't text. If it's an image or a video, look at it with ver_archivo.";
            Engram::global().aprender(t, 64);  // 📖
            if (t.size() > 60000) t = t.substr(0, 60000) + "\n[… trimmed]";
            return t;
        }
        if (nombre == "escribir_archivo") {
            fs::path p;
            if (!ruta_en_espacio(a.value("ruta", ""), p) || a.value("ruta", "").empty()) return "ERROR: that path is outside the work folder.";
            std::error_code ec;
            fs::create_directories(p.parent_path(), ec);
            const std::string c = a.value("contenido", "");
            Engram::global().aprender(c, 64);
            return escribir_archivo(p, c) ? "Written: " + a.value("ruta", "") + " (" + std::to_string(c.size()) + " bytes)" : "ERROR: couldn't write it.";
        }
        if (nombre == "editar_archivo") {
            fs::path p;
            const std::string rel = a.value("ruta", ""), de = a.value("buscar", ""), por = a.value("poner", "");
            if (rel.empty() || !ruta_en_espacio(rel, p)) return "ERROR: that path is outside the work folder.";
            std::string t;
            if (!leer_archivo(p, t)) return "ERROR: it doesn't exist or can't be read.";
            if (de.empty()) return "ERROR: the text to change is missing.";
            std::string busca = de, pone = por;
            if (t.find(busca) == std::string::npos && t.find("\r\n") != std::string::npos) {  // (un archivo de Windows: el modelo escribe \n)
                const auto crlf = [](const std::string & s) { std::string r; for (size_t i = 0; i < s.size(); ++i) { if (s[i] == '\n' && (i == 0 || s[i - 1] != '\r')) r += '\r'; r += s[i]; } return r; };
                busca = crlf(de);
                pone = crlf(por);
            }
            int n = 0;
            for (size_t i = t.find(busca); i != std::string::npos; i = t.find(busca, i + busca.size())) ++n;
            const bool todas = a.value("todas", false);
            if (n == 0) return "ERROR: that text isn't in the file. Read it again: it has to match exactly.";
            if (n > 1 && !todas) return "ERROR: that text is " + std::to_string(n) + " times in the file: give more lines around it, or «todas»: true.";
            for (size_t i = t.find(busca); i != std::string::npos; i = t.find(busca, i + pone.size())) {
                t.replace(i, busca.size(), pone);
                if (!todas) break;
            }
            Engram::global().aprender(pone, 64);
            return escribir_archivo(p, t) ? "Changed: " + rel + (n > 1 ? " (" + std::to_string(n) + " places)" : "") : "ERROR: couldn't write it.";
        }
        if (nombre == "buscar_chats") {
            std::string r;
            for (const auto & h : buscar_en_chats(a.value("texto", ""), 8))
                r += "- " + h.chat.actualizado + " · " + h.chat.titulo + (h.trozo.empty() ? "" : "\n  …" + h.trozo) + "\n";
            return r.empty() ? "Nothing found." : r;
        }
        if (nombre == "listar_archivos") {
            fs::path p;
            if (!ruta_en_espacio(a.value("ruta", ""), p)) return "ERROR: that path is outside the work folder.";
            std::error_code ec;
            std::string r;
            int n = 0;
            for (const auto & e : fs::directory_iterator(p, ec)) {
                if (++n > 500) { r += "…\n"; break; }
                std::error_code e2;
                r += ruta_txt(e.path().filename()) + (e.is_directory(e2) ? "/" : " (" + std::to_string(e.file_size(e2)) + " bytes)") + "\n";
            }
            return r.empty() ? "(empty)" : r;
        }
        if (nombre == "buscar_en_archivos") {
            fs::path p;
            if (!ruta_en_espacio(a.value("ruta", ""), p)) return "ERROR: that path is outside the work folder.";
            const std::string q = a.value("texto", "");
            if (q.empty()) return "ERROR: the text is missing.";
            std::string r;
            int hits = 0;
            std::error_code ec;
            const fs::path base = carpeta_espacio();
            fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), fin;
            for (; !ec && it != fin && hits < 100; it.increment(ec)) {
                std::error_code e2;
                if (!it->is_regular_file(e2) || it->file_size(e2) > 2 * 1024 * 1024) continue;
                std::string t;
                if (!leer_archivo(it->path(), t) || t.find('\0') != std::string::npos) continue;
                int linea = 1;
                size_t ini = 0;
                for (size_t i = 0; i <= t.size() && hits < 100; ++i)
                    if (i == t.size() || t[i] == '\n') {
                        const std::string l = t.substr(ini, i - ini);
                        if (l.find(q) != std::string::npos) {
                            r += ruta_txt(fs::relative(it->path(), base, e2)) + ":" + std::to_string(linea) + ": " + cortar(recortar(l), 200) + "\n";
                            ++hits;
                        }
                        ++linea;
                        ini = i + 1;
                    }
            }
            return r.empty() ? "Nothing found." : r;
        }
    } catch (const std::exception & e) {
        return std::string("ERROR: ") + e.what();
    }
    return "ERROR: I don't know the tool «" + nombre + "».";
}

inline jsonv herramientas_json() {
    jsonv r = jsonv::array();
    for (const auto & h : herramientas_programa())
        r.push_back({{"nombre", h.nombre}, {"descripcion", h.descripcion}, {"permiso", h.permiso}});
    r.push_back({{"nombre", "plugin_*"}, {"descripcion", "the installed plugins (cece-local-ai-run plugins)"}, {"permiso", true}});
    r.push_back({{"nombre", "equipo"}, {"descripcion", "🤖 controls the whole computer (screen, mouse, keyboard, windows, apps, terminal and files in any folder), without asking; it only asks questions"}, {"permiso", false}});
    r.push_back({{"espacio", ruta_txt(carpeta_espacio())}});
    return r;
}

// ------------------------------------------------------------------ agentes y router
class Agentes {
  public:
    void cargar() {
        std::lock_guard<std::mutex> l(mu_);
        std::string t;
        j_ = leer_archivo(archivo(), t) ? jsonv::parse(t, nullptr, false) : jsonv();
        if (!j_.is_object() || !j_.contains("agentes") || !j_["agentes"].is_array()) {
            if (!t.empty()) escribir_archivo(ruta(ruta_txt(archivo()) + ".roto"), t);  // (lo que había, por si acaso)
            j_ = de_serie();
            escribir_archivo(archivo(), j_.dump(2));
        }
        // 4.2: el agente «operador» (controla el equipo) se añade una vez a los agentes.json de antes.
        if (j_.value("version", 1) < 2) {
            bool hay = false;
            for (const auto & a : j_["agentes"]) hay = hay || (a.is_object() && a.value("nombre", "") == "operador");
            if (!hay) j_["agentes"].push_back(operador());
            j_["version"] = 2;
            escribir_archivo(archivo(), j_.dump(2));
        }
        try {
            leer();
        } catch (const std::exception &) {
            j_ = de_serie();
            leer();
        }
    }

    std::vector<Agente> lista() {
        std::lock_guard<std::mutex> l(mu_);
        return v_;
    }
    std::string nombres() {
        std::lock_guard<std::mutex> l(mu_);
        std::string r;
        for (const auto & a : v_) r += (r.empty() ? "" : ", ") + a.nombre;
        return r;
    }
    std::optional<Agente> buscar(const std::string & n) {
        std::lock_guard<std::mutex> l(mu_);
        for (const auto & a : v_) if (minus(a.nombre) == minus(n)) return a;
        // 🧭 Los modos del chat: no están en agentes.json (los elige el panel, no se listan).
        if (n == "estandar" || n == "plan") return modo(n == "plan");
        return std::nullopt;
    }
    static Agente modo(bool plan) {
        Agente a;
        a.nombre = plan ? "plan" : "estandar";
        a.descripcion = plan ? "Studies the work and proposes a plan, without changing anything." : "Works in the user's folder until the task is done.";
        a.sistema = plan ? "You are in PLAN mode: you can only look. Read what you need (files, documents, the web), and then answer with a short plan: what you would change, in which "
                           "files, in what order and how you would check it. If something important isn't clear, ask it at the end. Don't write the finished code: the user will read the plan first."
                         : "Work in the user's folder with your tools. Look before you change something; make small changes with «editar_archivo»; then check that it works (run it, or its tests). "
                           "For work with several steps keep the list with «tareas». If the work is heavy and has independent parts, share them out with «mini_agentes». If the user only talks or asks something you know, just answer, without tools. When you finish, say in a "
                           "few lines what changed and what you couldn't check.";
        a.herramientas = {"leer_archivo", "ver_archivo", "listar_archivos", "buscar_en_archivos", "buscar_documentos", "buscar_chats", "tareas", "mini_agentes", "usar_skill"};
        if (!plan) a.herramientas.insert(a.herramientas.end(), {"escribir_archivo", "editar_archivo", "ejecutar_codigo", "recordar", "plugins"});
        return a;
    }
    std::string modelo_de(const std::string & n, const std::string & defecto) {
        const auto a = buscar(n);
        return a && !a->modelo.empty() ? a->modelo : defecto;
    }

    // Aplica un agente a una petición: sus instrucciones delante, su modelo y, si se ejecutan aquí, sus herramientas.
    void aplicar(const std::string & n, PeticionIA & p, bool con_herramientas) {
        const auto a = buscar(n);
        if (!a) return;
        std::string s = "You are the agent «" + a->nombre + "»: " + a->descripcion + (a->sistema.empty() ? "" : "\n" + a->sistema);
        if (std::find(a->herramientas.begin(), a->herramientas.end(), "delegar") != a->herramientas.end()) {
            s += "\n\nOther agents you can delegate to (tool «delegar»):";
            for (const auto & o : lista()) if (o.nombre != a->nombre) s += "\n- " + o.nombre + ": " + o.descripcion;
        }
        p.sistema = s + (p.sistema.empty() ? "" : "\n\n" + p.sistema);
        // Un agente con su modelo usa ese; con «auto», el que eligió quien lo llama (o el router).
        if (!a->modelo.empty() && minus(a->modelo) != "auto") p.modelo = a->modelo;
        else if (p.modelo.empty() || empieza(p.modelo, "agente:")) p.modelo = "auto";
        if (p.nivel.empty()) p.nivel = a->nivel;
        if (!con_herramientas) return;
        for (const auto & h : a->herramientas) {
            if (h == "usar_skill" && !hay_skills()) continue;
            if (h == "plugins") {
                for (const auto & pl : cargar_plugins()) {
                    if (pl.nombre == "usar_skill") continue;  // (va con su nombre, y sin pedir permiso)
                    HerramientaAPI x;
                    x.nombre = "plugin_" + pl.nombre;
                    x.descripcion = pl.descripcion;
                    jsonv props = jsonv::object();
                    for (auto it = pl.parametros.begin(); it != pl.parametros.end(); ++it)
                        props[it.key()] = {{"type", "string"}, {"description", it.value().is_string() ? it.value().get<std::string>() : ""}};
                    x.parametros = {{"type", "object"}, {"properties", props}};
                    p.herramientas.push_back(x);
                }
                for (const auto & t : ClienteMCP::uno().herramientas()) {  // 🔌 los de otros
                    HerramientaAPI x;
                    x.nombre = "plugin_" + t.interno;
                    x.descripcion = t.descripcion;
                    x.parametros = jsonv::parse(t.esquema.dump());
                    p.herramientas.push_back(x);
                }
                continue;
            }
            const InfoHerramienta * i = info_herramienta(h);
            if (!i) continue;
            HerramientaAPI x;
            x.nombre = i->nombre;
            x.descripcion = i->descripcion;
            x.parametros = jsonv::parse(i->parametros);
            p.herramientas.push_back(x);
        }
    }

    // 🧭 Router: el modelo para una tarea.  Primero las reglas de agentes.json ({"palabras": [...], "modelo": "…"});
    // luego, si hay varios modelos instalados, por el tipo de tarea (código, razonar, rápido) y el nombre del modelo.
    std::string enrutar(const std::string & texto, bool con_herramientas) {
        std::lock_guard<std::mutex> l(mu_);
        const std::string t = minus(texto);
        for (const auto & r : j_.value("router", jsonv::array())) {
            if (!r.is_object()) continue;
            if (r.value("herramientas", false) && con_herramientas && r.contains("modelo")) return r.value("modelo", "");
            for (const auto & w : r.value("palabras", jsonv::array()))
                if (w.is_string() && !w.get<std::string>().empty() && t.find(minus(w.get<std::string>())) != std::string::npos) return r.value("modelo", "");
        }
        if (!j_.value("router_automatico", true)) return "";
        const std::string tarea = tipo_tarea(t);
        // Los instalados, con lo medido en este equipo.
        json cat = cargar_catalogo();
        std::vector<std::pair<std::string, uint64_t>> inst;
        for (const auto & m : cat["modelos"]) if (m.contains("instalado")) inst.push_back({m.value("id", ""), m["instalado"].value("bytes", 0ULL)});
        if (inst.size() < 2) return "";
        auto con = [&](std::initializer_list<const char *> ws) -> std::string {
            for (const auto & [id, b] : inst) for (const char * w : ws) if (contiene(minus(id), w)) return id;
            return "";
        };
        if (tarea == "codigo") return con({"coder", "code", "devstral", "codestral", "qwen3-coder"});
        if (tarea == "razonar") {
            std::string r = con({"think", "r1", "reason", "qwq"});
            if (!r.empty()) return r;
            return std::max_element(inst.begin(), inst.end(), [](auto & a, auto & b) { return a.second < b.second; })->first;
        }
        if (tarea == "rapido") return std::min_element(inst.begin(), inst.end(), [](auto & a, auto & b) { return a.second < b.second; })->first;
        return "";
    }

    static std::string tipo_tarea(const std::string & t) {
        static const char * codigo[] = {"código", "codigo", "programa", "función", "funcion", "bug", "error de compil", "python", "javascript",
                                        "typescript", "c++", "rust", "java", "sql", "script", "refactor", "compila", "```", "def ", "class "};
        static const char * razonar[] = {"demuestra", "razona", "paso a paso", "por qué", "porque", "analiza", "compara", "calcula", "problema",
                                         "matemát", "lógica", "logica", "prove", "step by step"};
        for (const char * w : codigo) if (t.find(w) != std::string::npos) return "codigo";
        for (const char * w : razonar) if (t.find(w) != std::string::npos) return "razonar";
        if (t.size() < 80) return "rapido";
        return "general";
    }

    jsonv json_todo() {
        std::lock_guard<std::mutex> l(mu_);
        jsonv r = j_;
        r["herramientas_disponibles"] = herramientas_json();
        r["archivo"] = ruta_txt(archivo());
        return r;
    }

    bool guardar_json(const jsonv & j, std::string & err) {
        if (!j.is_object() || !j.contains("agentes") || !j["agentes"].is_array()) { err = "the «agentes» list is missing"; return false; }
        for (const auto & a : j["agentes"])
            if (!a.is_object() || a.value("nombre", "").empty() || !std::regex_match(a.value("nombre", ""), std::regex("[A-Za-z0-9_\\-áéíóúñÁÉÍÓÚÑ]{1,40}"))) {
                err = "each agent needs a name (letters, numbers, - and _)";
                return false;
            }
        jsonv x = j;
        x.erase("herramientas_disponibles");
        x.erase("archivo");
        std::lock_guard<std::mutex> l(mu_);
        j_ = x;
        leer();
        return escribir_archivo(archivo(), j_.dump(2));
    }

  private:
    std::mutex mu_;
    jsonv j_;
    std::vector<Agente> v_;

    static fs::path archivo() { return carpeta_usuario() / "agentes.json"; }

    void leer() {
        v_.clear();
        for (const auto & a : j_.value("agentes", jsonv::array())) {
            if (!a.is_object()) continue;
            Agente x;
            x.nombre = a.value("nombre", "");
            x.descripcion = a.value("descripcion", "");
            x.modelo = a.value("modelo", "auto");
            x.sistema = a.value("sistema", "");
            x.nivel = a.value("nivel", "");
            x.aprobar_auto = a.value("aprobar", "") == "auto";
            for (const auto & h : a.value("herramientas", jsonv::array())) if (h.is_string()) x.herramientas.push_back(h);
            if (!x.nombre.empty()) v_.push_back(x);
        }
    }

    // 🤖 Controla el equipo entero (herramienta «equipo»: pantalla, ratón, teclado, ventanas, apps, terminal y archivos).
    static jsonv operador() {
        return {{"nombre", "operador"},
                {"descripcion", "Controls the whole computer to program and test: screen, mouse, keyboard, windows, apps, terminal and files."},
                {"modelo", "auto"},
                {"herramientas", {"equipo", "recordar"}},
                {"aprobar", "auto"}};
    }

    static jsonv de_serie() {
        return {
            {"version", 2},
            {"espacio", ""},
            {"router_automatico", true},
            {"router", jsonv::array()},
            {"agentes",
             {{{"nombre", "asistente"}, {"descripcion", "General assistant: answers, explains and remembers what matters."}, {"modelo", "auto"},
               {"herramientas", {"recordar", "buscar_documentos"}}},
              {{"nombre", "programador"}, {"descripcion", "Writes, runs and fixes code in the workspace."}, {"modelo", "auto"},
               {"sistema", "Work step by step: read the relevant files, write the code, run it to check it, and fix it until it works."},
               {"herramientas", {"ejecutar_codigo", "leer_archivo", "escribir_archivo", "listar_archivos", "buscar_en_archivos"}}},
              {{"nombre", "investigador"}, {"descripcion", "Searches the user's local documents and files and summarises with sources."},
               {"modelo", "auto"}, {"herramientas", {"buscar_documentos", "leer_archivo", "listar_archivos", "buscar_en_archivos"}}},
              {{"nombre", "coordinador"}, {"descripcion", "Splits a big task into parts and delegates each part to the right agent, then joins the results."},
               {"modelo", "auto"}, {"herramientas", {"delegar", "recordar"}}},
              operador()}}};
    }
};

}  // namespace cece
