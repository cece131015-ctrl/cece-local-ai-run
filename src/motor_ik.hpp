// motor_ik.hpp - ⚡ ik_llama.cpp entero: lee y escribe con ik_llama.cpp los modelos que el motor propio aún no sabe
// ejecutar (en vez de llama.cpp).
//
// ik_llama.cpp va en su propio programa (cece-ik-servidor, su llama-server, compilado aparte: tiene su ggml y su llama con
// los mismos nombres que los de llama.cpp, así que no pueden ir dentro del mismo programa).  Se arranca en 127.0.0.1 con un
// puerto libre, solo para este programa, y se le habla con la API de OpenAI (como a un proveedor por API, pero en tu equipo
// y sin clave).  Con la gráfica si se compiló con CUDA (--fit reparte lo que cabe en la VRAM y el resto va en la RAM), su
// proyector de imágenes si el modelo lo tiene (ve imágenes y la pantalla) y la especulativa del modelo (MTP dentro del
// modelo o un borrador DFlash en su carpeta).  Se para al salir (en Windows, también si el programa se cierra de golpe).
#pragma once

#include "lector_ik.hpp"
#include "motor_remoto.hpp"
#include "plan.hpp"

#include <chrono>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <csignal>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/prctl.h>
#endif
#endif

namespace cece {

// El servidor de ik_llama.cpp: junto al programa (o CECE_IK_SERVIDOR).
inline fs::path ruta_servidor_ik() {
    if (const std::string e = entorno("CECE_IK_SERVIDOR"); !e.empty()) return ruta(e);
#if defined(_WIN32)
    return carpeta_del_programa() / "cece-ik-servidor.exe";
#else
    return carpeta_del_programa() / "cece-ik-servidor";
#endif
}

// ¿Se compiló con la gráfica (CUDA)?  El instalador deja una marca junto al programa.
inline bool ik_servidor_con_gpu() {
    std::error_code ec;
    fs::path p = ruta_servidor_ik();
    p.replace_extension(".gpu");
    return fs::exists(p, ec);
}

inline bool ik_servidor_disponible(std::string * por_que = nullptr) {
    std::error_code ec;
    if (fs::exists(ruta_servidor_ik(), ec)) return true;
    if (por_que)
        *por_que = "no está cece-ik-servidor (ik_llama.cpp entero) junto al programa: vuelve a ejecutar el instalador "
                   "(lo compila; si falla, sigue llama.cpp)";
    return false;
}

// Un puerto libre en 127.0.0.1 (el sistema da uno al pedir el 0).
inline int puerto_libre() {
#if defined(_WIN32)
    WSADATA w;
    if (WSAStartup(MAKEWORD(2, 2), &w) != 0) return 0;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) { WSACleanup(); return 0; }
#else
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return 0;
#endif
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    int puerto = 0;
    if (bind(s, (sockaddr *) &a, sizeof a) == 0) {
        socklen_t n = sizeof a;
        if (getsockname(s, (sockaddr *) &a, &n) == 0) puerto = ntohs(a.sin_port);
    }
#if defined(_WIN32)
    closesocket(s);
    WSACleanup();
#else
    close(s);
#endif
    return puerto;
}

// Un programa hijo que vive mientras viva este (su salida va a un archivo de registro).
class ProcesoHijo {
  public:
    ProcesoHijo() = default;
    ProcesoHijo(const ProcesoHijo &) = delete;
    ProcesoHijo & operator=(const ProcesoHijo &) = delete;
    ~ProcesoHijo() { parar(); }

    bool arrancar(const fs::path & programa, const std::vector<std::string> & args, const fs::path & registro, std::string & err) {
        parar();
        std::error_code ec;
        fs::create_directories(registro.parent_path(), ec);
#if defined(_WIN32)
        auto cita = [](const std::wstring & a) {
            if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos) return a;
            std::wstring r = L"\"";
            size_t barras = 0;
            for (wchar_t c : a) {
                if (c == L'\\') { ++barras; continue; }
                if (c == L'"') r.append(barras * 2 + 1, L'\\');
                else r.append(barras, L'\\');
                barras = 0;
                r += c;
            }
            r.append(barras * 2, L'\\');
            return r + L"\"";
        };
        std::wstring linea = cita(programa.wstring());
        for (const auto & a : args) linea += L" " + cita(ancho(a));
        SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
        HANDLE log = CreateFileW(registro.wstring().c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
        HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
        STARTUPINFOEXW sx{};
        sx.StartupInfo.cb = sizeof sx;
        sx.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        sx.StartupInfo.hStdInput = nul;
        sx.StartupInfo.hStdOutput = log;
        sx.StartupInfo.hStdError = log;
        // Solo hereda el registro y NUL (no los sockets del servidor ni otros archivos abiertos).
        HANDLE heredar[2] = {nul, log};
        SIZE_T tam = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &tam);
        std::vector<char> lista_attr(tam ? tam : 64);
        sx.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(lista_attr.data());
        bool con_lista = InitializeProcThreadAttributeList(sx.lpAttributeList, 1, 0, &tam) &&
                         UpdateProcThreadAttribute(sx.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, heredar, sizeof heredar, nullptr, nullptr);
        if (!con_lista) sx.lpAttributeList = nullptr;
        PROCESS_INFORMATION pi{};
        job_ = CreateJobObjectW(nullptr, nullptr);
        if (job_) {
            // Si este programa se cierra de golpe (o lo cierran), Windows cierra también el servidor.
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
            li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &li, sizeof li);
        }
        // (en su carpeta: ik_llama.cpp escribe ahí su llama.log; en la del usuario a veces no puede)
        const std::wstring dir = registro.parent_path().wstring();
        const BOOL ok = CreateProcessW(nullptr, linea.data(), nullptr, nullptr, TRUE,
                                       CREATE_NO_WINDOW | CREATE_SUSPENDED | (con_lista ? EXTENDED_STARTUPINFO_PRESENT : 0), nullptr,
                                       dir.empty() ? nullptr : dir.c_str(), &sx.StartupInfo, &pi);
        if (con_lista) DeleteProcThreadAttributeList(sx.lpAttributeList);
        if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
        if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
        if (!ok) {
            err = "no se pudo arrancar " + ruta_txt(programa.filename()) + " (error " + std::to_string(GetLastError()) + ")";
            if (job_) { CloseHandle(job_); job_ = nullptr; }
            return false;
        }
        if (job_) AssignProcessToJobObject(job_, pi.hProcess);
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        proc_ = pi.hProcess;
        return true;
#else
        const int log = ::open(ruta_txt(registro).c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        const pid_t padre = getpid();
        // Todo lo que necesita el hijo, antes de fork (después, en un programa con hilos, solo se puede llamar a lo seguro).
        std::vector<std::string> todo{ruta_txt(programa)};
        todo.insert(todo.end(), args.begin(), args.end());
        std::vector<char *> v;
        for (auto & a : todo) v.push_back(a.data());
        v.push_back(nullptr);
        const int nul = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
        const std::string dir = ruta_txt(registro.parent_path());  // (ahí escribe su llama.log)
        pid_ = fork();
        if (pid_ < 0) {
            err = "no se pudo arrancar " + ruta_txt(programa.filename());
            if (log >= 0) ::close(log);
            if (nul >= 0) ::close(nul);
            return false;
        }
        if (pid_ == 0) {
#if defined(__linux__)
            prctl(PR_SET_PDEATHSIG, SIGTERM);  // si este programa muere, el servidor también
            if (getppid() != padre) _exit(1);
#else
            (void) padre;
#endif
            setpgid(0, 0);  // (Ctrl+C en la terminal no le llega: lo para este programa)
            if (nul >= 0) dup2(nul, 0);
            if (log >= 0) { dup2(log, 1); dup2(log, 2); }
            if (!dir.empty() && chdir(dir.c_str()) != 0) { /* sigue en la carpeta de antes */ }
            execv(v[0], v.data());
            _exit(127);
        }
        if (log >= 0) ::close(log);
        if (nul >= 0) ::close(nul);
        return true;
#endif
    }

    bool vivo() {
#if defined(_WIN32)
        return proc_ && WaitForSingleObject(proc_, 0) == WAIT_TIMEOUT;
#else
        if (pid_ <= 0) return false;
        int st = 0;
        const pid_t r = waitpid(pid_, &st, WNOHANG);
        if (r == pid_) { pid_ = -1; return false; }
        return r == 0;
#endif
    }

    void parar() {
#if defined(_WIN32)
        if (job_) { TerminateJobObject(job_, 1); }
        if (proc_) { WaitForSingleObject(proc_, 5000); CloseHandle(proc_); proc_ = nullptr; }
        if (job_) { CloseHandle(job_); job_ = nullptr; }
#else
        if (pid_ <= 0) return;
        kill(pid_, SIGTERM);
        for (int i = 0; i < 50; ++i) {  // hasta 5 s para que suelte la memoria; luego, a la fuerza
            int st = 0;
            if (waitpid(pid_, &st, WNOHANG) == pid_) { pid_ = -1; return; }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        kill(pid_, SIGKILL);
        int st = 0;
        waitpid(pid_, &st, 0);
        pid_ = -1;
#endif
    }

  private:
#if defined(_WIN32)
    static std::wstring ancho(const std::string & s) { return ruta(s).wstring(); }
    HANDLE proc_ = nullptr, job_ = nullptr;
#else
    pid_t pid_ = -1;
#endif
};

struct OpcionesIk {
    bool vision = true;        // con su mmproj, si lo tiene
    bool especulativa = true;  // MTP del modelo o borrador DFlash de su carpeta
    bool gpu = true;           // -ngl + --fit (si se compiló con CUDA)
    int espera_s = 3600;       // cargar un modelo grande del disco puede tardar
};

// Las últimas líneas del registro del servidor (para decir por qué no arrancó).
inline std::string cola_registro(const fs::path & f, size_t lineas = 6, bool solo_errores = false) {
    std::string t;
    if (!leer_archivo(f, t)) return "";
    std::vector<std::string> v;
    size_t i = 0;
    while (i < t.size()) {
        size_t j = t.find('\n', i);
        if (j == std::string::npos) j = t.size();
        const std::string l = recortar(t.substr(i, j - i));
        if (!l.empty()) v.push_back(l);
        i = j + 1;
    }
    // Primero las líneas con «error»: son las que dicen qué pasó.
    std::string r;
    for (const auto & l : v)
        if (contiene(minus(l), "error") || contiene(minus(l), "failed") || contiene(minus(l), "unknown model architecture"))
            r += (r.empty() ? "" : " · ") + l;
    if (!r.empty() || solo_errores) return cortar(r, 600);
    for (size_t k = v.size() > lineas ? v.size() - lineas : 0; k < v.size(); ++k) r += (r.empty() ? "" : " · ") + v[k];
    return cortar(r, 600);
}

inline const Proveedor & proveedor_ik() {
    static const Proveedor p{"ik", "ik_llama.cpp", FormaApi::OpenAI, "http://127.0.0.1", "", "", "", "local", 131072, 262144};
    return p;
}

// ⚡ El motor: MotorRemoto hablando con el servidor de ik_llama.cpp en este equipo.
class MotorIk : public MotorRemoto {
  public:
    ~MotorIk() { proc_.parar(); }

    bool cargar(const InfoModelo & m, const Plan & p, const Equipo & e, std::string & err, const OpcionesIk & o = {}) {
        if (!ik_servidor_disponible(&err)) return false;
        ctx_ = std::max<uint32_t>(2048, p.cp.n_ctx > 0 ? p.cp.n_ctx : 8192);
        const int hilos = std::max(1, (int) (p.cp.n_threads > 0 ? p.cp.n_threads : e.nucleos));
        registro_ = carpeta_datos() / "registros" / "ik-servidor.log";
        // La gráfica, solo si ik_llama.cpp se compiló con CUDA y hay una NVIDIA (ik_llama.cpp no mantiene Vulkan).
        bool nvidia = false;
        for (const auto & g : e.gpus)
            if (!g.integrada && (g.fabricante == Fabricante::NVIDIA || contiene(minus(g.descripcion), "nvidia"))) nvidia = true;
        const bool hay_gpu = o.gpu && nvidia && ik_servidor_con_gpu();
        if (o.gpu && nvidia && !ik_servidor_con_gpu())
            aviso_gpu_ = "ik_llama.cpp va solo con la CPU: para que use tu NVIDIA, instala el CUDA Toolkit (winget install Nvidia.CUDA) y "
                     "vuelve a ejecutar el instalador";
        // Su caché de prompts en la RAM: 8 GB de serie, demasiado con 16 GB.  Un octavo de la RAM, como mucho 4 GB.
        const uint64_t cache_mb = std::max<uint64_t>(256, std::min<uint64_t>(4096, e.ram_total / 8 / (1024 * 1024)));
        // Borrador DFlash en la carpeta del modelo (los repos lo publican como dflash-<modelo>-<cuant>.gguf).
        fs::path dflash;
        std::error_code ec;
        if (o.especulativa)
            for (const auto & f : fs::directory_iterator(m.archivos.at(0).parent_path().empty() ? fs::path(".") : m.archivos[0].parent_path(), ec)) {
                const std::string n = minus(ruta_txt(f.path().filename()));
                if (termina(n, ".gguf") && contiene(n, "dflash")) { dflash = f.path(); break; }
            }
        // Tres intentos, de más a menos: con todo; sin especulativa; solo la CPU y lo básico.
        for (int intento = 0; intento < 3; ++intento) {
            const bool con_gpu = hay_gpu && intento < 2, con_esp = o.especulativa && intento == 0;
            std::vector<std::string> args = {"-m", ruta_txt(m.archivos.at(0)), "--host", "127.0.0.1", "--port", "0", "-c", std::to_string(ctx_),
                                             "-t", std::to_string(hilos), "-np", "1", "-fa", "on", "--jinja", "--alias", "local",
                                             "--reasoning-format", "deepseek"};
            if (p.cp.n_threads_batch > 0) { args.push_back("-tb"); args.push_back(std::to_string(p.cp.n_threads_batch)); }
            if (e.ram_total > 0) { args.push_back("--cache-ram"); args.push_back(std::to_string(cache_mb)); }
            if (con_gpu) { args.push_back("-ngl"); args.push_back("999"); args.push_back("--fit"); }
            vision_ = o.vision && !m.mmproj.empty() && intento < 2;
            if (vision_) { args.push_back("--mmproj"); args.push_back(ruta_txt(m.mmproj)); }
            espec_.clear();
            if (con_esp && !dflash.empty()) { args.insert(args.end(), {"-md", ruta_txt(dflash), "--spec-type", "dflash"}); espec_ = "DFlash (" + ruta_txt(dflash.filename()) + ")"; }
            else if (con_esp && m.capas_mtp > 0) { args.insert(args.end(), {"--spec-type", "mtp"}); espec_ = "MTP del modelo"; }
            puerto_ = puerto_libre();
            if (puerto_ <= 0) { err = "no encuentro un puerto libre en 127.0.0.1"; return false; }
            args[5] = std::to_string(puerto_);
            if (!proc_.arrancar(ruta_servidor_ik(), args, registro_, err)) return false;
            args_ = args;
            std::printf("%s   ⚡ ik_llama.cpp cargando el modelo%s%s%s…%s\n", TENUE, con_gpu ? " (gráfica + RAM)" : " (CPU)",
                        espec_.empty() ? "" : (" · especulativa " + espec_).c_str(), vision_ ? " · 👁 visión" : "", RESET);
            std::fflush(stdout);
            const int r = esperar_listo(o.espera_s);
            if (r == 1) break;
            if (r == -2) { proc_.parar(); err = "carga interrumpida"; return false; }
            const std::string por_que = cola_registro(registro_);
            proc_.parar();
            // Si no sabe leer el modelo (arquitectura o tokenizador que no conoce), no sirve probar de otra manera.
            const std::string pq = minus(por_que);
            const bool no_lo_lee = contiene(pq, "unknown model architecture") || contiene(pq, "unknown tokenizer") ||
                                   contiene(pq, "error loading model vocabulary") || contiene(pq, "error loading model architecture") ||
                                   contiene(pq, "invalid magic") || contiene(pq, "failed to read magic");
            if (intento == 2 || r == -3 || no_lo_lee) {
                err = "ik_llama.cpp no pudo cargar el modelo" + (por_que.empty() ? std::string() : ": " + por_que) + " (registro: " + ruta_txt(registro_) + ")";
                return false;
            }
            std::printf("%s   ⚠ ik_llama.cpp no arrancó así (%s): pruebo %s%s\n", AMARILLO, cortar(por_que, 200).c_str(),
                        intento == 0 ? "sin especulativa" : "solo con la CPU", RESET);
        }
        Destino d;
        d.prov = &proveedor_ik();
        d.modelo = "local";
        configurar(d, "", "http://127.0.0.1:" + std::to_string(puerto_) + "/v1", (uint32_t) (ctx_ * 0.9));
        ve_local_ = vision_;
        desc_ = "ik_llama.cpp " + std::string(cece_ik_commit_corto()) + " (lee y escribe) · " + m.arch + " · " + m.tipo_principal +
                " · contexto " + std::to_string(ctx_) + (hay_gpu ? " · gráfica + RAM" : " · CPU") +
                (espec_.empty() ? "" : " · especulativa " + espec_) + (vision_ ? " · 👁 ve imágenes" : "");
        return true;
    }

    // Si el servidor de ik_llama.cpp se cerró (falta de memoria, por ejemplo), se vuelve a arrancar antes de responder.
    template <class... A>
    auto responder(A &&... a) {
        revivir();
        return MotorRemoto::responder(std::forward<A>(a)...);
    }

    std::string descripcion() const { return desc_; }
    uint32_t contexto() const { return ctx_; }
    bool especulativa() const { return !espec_.empty(); }
    const std::string & aviso_especulativa() const { return aviso_; }
    const std::string & aviso_gpu() const { return aviso_gpu_; }
    bool tiene_expertos() const { return false; }
    bool usa_cocina() const { return false; }
    std::string estadisticas() const { return ""; }
    std::string huella_estado() const { return "ik"; }
    const fs::path & registro() const { return registro_; }

    // Bench: una respuesta de verdad, medida.
    Respuesta medir(int n_prompt, int n_gen, bool) {
        Mensaje u;
        u.rol = "user";
        std::string t;
        while ((int) t.size() < n_prompt * 4) t += "Cuenta despacio del uno al cien, con palabras, y explica cada número. ";
        u.texto = t;
        NivelPensar nv;
        nv.nombre = "no";
        int olv = 0;
        const std::vector<Mensaje> v{u};
        return responder(v, std::string(), nv, std::max(8, n_gen), olv);
    }

  private:
    void revivir() {
        if (args_.empty() || proc_.vivo()) return;
        const std::string por_que = cola_registro(registro_, 6, true);
        std::printf("\n%s⚡ ik_llama.cpp se había cerrado%s%s: lo vuelvo a arrancar…%s\n", AMARILLO, por_que.empty() ? "" : " (",
                    por_que.empty() ? "" : (cortar(por_que, 160) + ")").c_str(), RESET);
        std::fflush(stdout);
        const int p = puerto_libre();
        if (p > 0) {
            puerto_ = p;
            args_[5] = std::to_string(p);
        }
        std::string err;
        if (proc_.arrancar(ruta_servidor_ik(), args_, registro_, err) && esperar_listo(600) == 1) {
            Destino d;
            d.prov = &proveedor_ik();
            d.modelo = "local";
            configurar(d, "", "http://127.0.0.1:" + std::to_string(puerto_) + "/v1", (uint32_t) (ctx_ * 0.9));
        }
    }

    // 1 listo · -1 el servidor se cerró · -2 Ctrl+C · -3 no respondió a tiempo
    int esperar_listo(int espera_s) {
        const auto t0 = std::chrono::steady_clock::now();
        const std::string url = "http://127.0.0.1:" + std::to_string(puerto_) + "/health";
        while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < espera_s) {
            if (hay_que_parar()) return -2;
            if (!proc_.vivo()) return -1;
            std::string e2;
            FILE * f = abrir_curl("GET", url, {"Accept: application/json"}, nullptr, e2);
            if (f) {
                std::string linea;
                int http = 0;
                while (leer_linea_tubo(f, linea))
                    if (linea.rfind("[[HTTP ", 0) == 0) http = std::atoi(linea.c_str() + 7);
                cerrar_curl(f);
                if (http == 200) return 1;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }
        return -3;
    }

    static const char * cece_ik_commit_corto() { return "b08153a"; }

    ProcesoHijo proc_;
    std::vector<std::string> args_;  // los del arranque que funcionó (para volver a arrancarlo)
    fs::path registro_;
    int puerto_ = 0;
    uint32_t ctx_ = 0;
    bool vision_ = false;
    std::string espec_, aviso_, aviso_gpu_, desc_;
};

}  // namespace cece
