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
#include "optimizar.hpp"
#include "engram.hpp"
#include "borrador.hpp"
#include "motor_remoto.hpp"
#include "plan.hpp"
#include "velocidades.hpp"

#include <functional>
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

// El servidor de ik_llama.cpp: junto al programa (o CECE_IK_SERVIDOR).  Con el instalador rápido, el de CUDA se descarga
// aparte (cece-ik-servidor-cuda) y va primero.
inline fs::path ruta_servidor_ik() {
    if (const std::string e = entorno("CECE_IK_SERVIDOR"); !e.empty()) return ruta(e);
#if defined(_WIN32)
    const char * const ext = ".exe";
#else
    const char * const ext = "";
#endif
    std::error_code ec;
    if (const fs::path c = carpeta_del_programa() / (std::string("cece-ik-servidor-cuda") + ext); fs::exists(c, ec)) return c;
    if (const fs::path a = carpeta_ik() / (std::string("cece-ik-servidor") + ext); fs::exists(a, ec)) return a;
    return carpeta_del_programa() / (std::string("cece-ik-servidor") + ext);
}

// ¿Se compiló con la gráfica (CUDA)?  El instalador deja una marca junto al programa.
inline bool ik_servidor_con_gpu() {
    std::error_code ec;
    fs::path p = ruta_servidor_ik();
    p.replace_extension(".gpu");
    return fs::exists(p, ec);
}

inline constexpr const char * kIkVersion = "a65eac8";  // (el commit de lector-ik/ e ik-servidor/)

// 📦 El de CUDA se publica aparte y tarda más: tras actualizar puede quedar el de la versión anterior.  Sirve igual para lo que ya
// sabía; si no puede con un modelo, está el nuevo con la CPU.  Devuelve ese, o vacío si no hace falta.
inline fs::path ik_servidor_mas_nuevo() {
    if (!entorno("CECE_IK_SERVIDOR").empty() || !ik_servidor_con_gpu()) return {};
    const fs::path usa = ruta_servidor_ik();
    fs::path marca = usa;
    marca.replace_extension(".gpu");
    std::string t;
    if (!contiene(ruta_txt(usa.filename()), "-cuda") || (leer_archivo(marca, t) && contiene(t, kIkVersion))) return {};
    std::error_code ec;
    const std::string n = "cece-ik-servidor" + ruta_txt(usa.extension());
    for (const fs::path & d : {carpeta_ik(), carpeta_del_programa()})
        if (fs::exists(d / n, ec)) return d / n;
    return {};
}

inline bool ik_servidor_disponible(std::string * por_que = nullptr) {
    std::error_code ec;
    if (fs::exists(ruta_servidor_ik(), ec)) return true;
    if (por_que)
        *por_que = "cece-ik-servidor (full ik_llama.cpp) isn't next to the program: run the installer again "
                   "(it builds it; if that fails, llama.cpp takes over)";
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
// 🎮 Un programa con CUDA usa la NVIDIA para leer el prompt aunque se le pida ir con la CPU.  Si se eligió otra tarjeta, o ninguna, los
// que se arranquen mientras esto viva no la ven.
class EsconderCuda {
  public:
    explicit EsconderCuda(bool si) : si_(si) {
        if (!si_) return;
        habia_ = std::getenv("CUDA_VISIBLE_DEVICES") != nullptr;
        antes_ = entorno("CUDA_VISIBLE_DEVICES");
        poner_entorno("CUDA_VISIBLE_DEVICES", "-1");
    }
    ~EsconderCuda() {
        if (!si_) return;
        if (habia_) poner_entorno("CUDA_VISIBLE_DEVICES", antes_);
        else quitar_entorno("CUDA_VISIBLE_DEVICES");
    }
    EsconderCuda(const EsconderCuda &) = delete;
    EsconderCuda & operator=(const EsconderCuda &) = delete;

  private:
    bool si_, habia_ = false;
    std::string antes_;
};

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
            err = "couldn't start " + ruta_txt(programa.filename()) + " (error " + std::to_string(GetLastError()) + ")";
            if (job_) { CloseHandle(job_); job_ = nullptr; }
            return false;
        }
        if (job_) AssignProcessToJobObject(job_, pi.hProcess);
        optimizar::rendimiento(pi.hProcess);  // 🏎️ (sin ventana: Windows 11 lo pondría en modo ahorro)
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
            err = "couldn't start " + ruta_txt(programa.filename());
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
    bool vision_obligada = false;  // aunque no quepa todo (hay una imagen que mirar, o «--vision always»)
    bool especulativa = true;  // MTP del modelo o borrador DFlash de su carpeta
    bool gpu = true;           // -ngl + --fit (si se compiló con CUDA)
    bool magnitude = true;     // ¿decir que Magnitude lo repartiría entre varias gráficas?  (no, si ya se vio que no)
    int espera_s = 3600;       // cargar un modelo grande del disco puede tardar
};

// Lo que Magnitude escribe cuando todo va bien (por dónde va la carga y con qué ha quedado): no dice por qué se cerró.
inline bool magnitude_va_bien(const std::string & l) {
    for (const char * p : {"load ", "host resolution", "worker readiness", "model=", "serving http", "devices ", "one device"})
        if (empieza(l, std::string("magnitude-engine: ") + p)) return true;
    return false;
}

// Las últimas líneas del registro del servidor (para decir por qué no arrancó).
inline std::string cola_registro(const fs::path & f, size_t lineas = 6, bool solo_errores = false, size_t hasta = 600) {
    std::string t;
    if (!leer_archivo(f, t)) return "";
    std::vector<std::string> v;
    size_t i = 0;
    while (i < t.size()) {
        size_t j = t.find('\n', i);
        if (j == std::string::npos) j = t.size();
        const std::string l = recortar(t.substr(i, j - i));
        // (Lo que no dice qué pasó: la rutina y que no haya una NVIDIA encendida, que con batería es lo normal.)
        const bool rutina = contiene(l, " INFO ") || contiene(l, " DEBUG ") || contiene(l, " TRACE ") || contiene(l, "ggml_cuda_init") ||
                            contiene(l, "ggml_cuda_host_malloc") || contiene(l, "no CUDA-capable device");
        if (!l.empty() && !rutina) v.push_back(l);
        i = j + 1;
    }
    // Magnitude dice al cerrarse por qué, en una línea suya; lo demás son medidas (que también hablan de «error»).
    for (size_t k = v.size(); k-- > 0;)
        if (empieza(v[k], "magnitude-engine: ") && !contiene(v[k], "worker ended") && !magnitude_va_bien(v[k])) return cortar(v[k], hasta);
    // Primero las líneas con «error»: son las que dicen qué pasó.
    std::string r;
    for (const auto & l : v)
        if (contiene(minus(l), "error") || contiene(minus(l), "failed") || contiene(minus(l), "unknown model architecture"))
            r += (r.empty() ? "" : " · ") + l;
    if (!r.empty() || solo_errores) return cortar(r, hasta);
    for (size_t k = v.size() > lineas ? v.size() - lineas : 0; k < v.size(); ++k) r += (r.empty() ? "" : " · ") + v[k];
    return cortar(r, hasta);
}

inline const Proveedor & proveedor_ik() {
    static const Proveedor p{"ik", "ik_llama.cpp", FormaApi::OpenAI, "http://127.0.0.1", "", "", "", "local", 131072, 262144};
    return p;
}

// 🖥 Un motor que es un servidor en este equipo (ik_llama.cpp, Magnitude…): un programa aparte que se arranca en 127.0.0.1
// con un puerto libre y se le habla con la API de OpenAI (como a un proveedor por API, pero sin clave).  Se para al salir
// y se vuelve a arrancar solo si se cierra.
// Quien abre el modelo puede querer contar cómo va (el panel: «preparando… 45 s»).  Se llama desde su mismo hilo.
inline thread_local std::function<void(const std::string &)> g_al_cargar;
inline thread_local std::function<void(const std::string &)> g_avance_carga;  // (lo mismo para el monitor del panel; no quita la barra de la terminal)

class MotorLocal : public MotorRemoto {
  public:
    ~MotorLocal() { proc_.parar(); }

    // 📝 Lo que un motor no sabe leer de un modelo no cambia hasta que cambia el motor (o el archivo): se apunta y la próxima
    // vez se pasa directamente al siguiente motor, sin repetir los intentos ni el error.  (A la semana se vuelve a probar, por
    // si fue otra cosa.)
    static constexpr int kNotas = 2;  // (cambia si cambia cómo se decide quién tuvo la culpa: las de antes no valen)
    static fs::path nota_de(const InfoModelo & m, const char * motor) {
        return carpeta_datos() / "perfiles" / ruta(ruta_txt(m.archivos.at(0).stem()) + "." + motor + ".no.json");
    }
    static std::string recordar(const InfoModelo & m, const char * motor, const char * version, const char * clave) {
        std::string t;
        if (leer_archivo(nota_de(m, motor), t)) try {
            const auto j = nlohmann::json::parse(t);
            if (j.value("version", std::string()) == version && j.value("notas", 0) == kNotas && j.value("bytes", (uint64_t) 0) == m.bytes_total &&
                (long long) std::time(nullptr) - j.value("cuando", 0LL) < 7 * 86400) return j.value(clave, std::string());
        } catch (const std::exception &) {}
        return "";
    }
    static void apuntar_no(const InfoModelo & m, const char * motor, const char * version, const char * clave, const std::string & por) {
        nlohmann::json j = {{"version", version}, {"notas", kNotas}, {"bytes", m.bytes_total}, {"cuando", (long long) std::time(nullptr)}};
        for (const char * k : {"modelo", "vision", "borrador", "memoria", "grafica"})
            if (const std::string ya = recordar(m, motor, version, k); !ya.empty()) j[k] = ya;
        j[clave] = por;
        std::error_code ec;
        fs::create_directories(nota_de(m, motor).parent_path(), ec);
        (void) escribir_archivo(nota_de(m, motor), j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace));
    }

    // Si el servidor se cerró (falta de memoria, por ejemplo), se vuelve a arrancar antes de responder.
    template <class... A>
    auto responder(A &&... a) {
        revivir();
        auto r = MotorRemoto::responder(std::forward<A>(a)...);
        vigilar_borrador(r.propuestos, r.aceptados);
        // (LocalMaxxer va llenando la gráfica durante la primera respuesta: esa no cuenta)
        if (prov_ && r.error.empty() && (std::string(prov_->id) != "localmaxxer" || r.tokens < 48 || ++medidas_ > 1)) velocidad::apuntar(clave_vel_, prov_->id, r.tok_s, r.tokens);
        return r;
    }
    // 📈 Lo que escriba desde ahora cuenta para saber qué motor va más rápido con este modelo.
    void medir_para(const InfoModelo & m) { clave_vel_ = velocidad::clave(m); medidas_ = 0; }

    std::string descripcion() const { return desc_; }
    uint32_t contexto() const { return ctx_; }
    bool especulativa() const { return !espec_.empty(); }
    const std::string & aviso_especulativa() const { return aviso_; }
    const std::string & aviso_gpu() const { return aviso_gpu_; }
    bool tiene_expertos() const { return false; }
    bool usa_cocina() const { return false; }
    std::string estadisticas() const { return ""; }
    std::string huella_estado() const { return prov_ ? prov_->id : "local"; }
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
        // (sin la caché del prompt: si no, desde la 2.ª vuelta «leería» un solo token y la velocidad de lectura no valdría)
        sin_cache_ = true;
        medidas_ = std::max(medidas_, 1);  // (en «bench» cuentan todas)
        const Respuesta r = responder(v, std::string(), nv, std::max(8, n_gen), olv);
        sin_cache_ = false;
        return r;
    }

  protected:
    // Arranca `programa` con `args` (el valor del puerto va en args[i_puerto]) y espera a que responda.
    // 1 listo · -1 se cerró · -2 Ctrl+C · -3 no respondió a tiempo · -4 no se pudo arrancar (err)
    int arrancar(const fs::path & programa, std::vector<std::string> args, size_t i_puerto, int espera_s, std::string & err) {
        puerto_ = puerto_libre();
        if (puerto_ <= 0) { err = "I can't find a free port on 127.0.0.1"; return -4; }
        args.at(i_puerto) = std::to_string(puerto_);
        {
            const EsconderCuda sin_ella(sin_cuda_);
            // 💾 Con la gráfica, ik_llama.cpp copia a la RAM todo lo que no entra en ella, aunque no quepa: con 16 GB, veinte iban al archivo
            // de paginación (un minuto para abrirse, y el equipo entero parado).  Con esto se quedan en su archivo, como sin gráfica.
            if (de_disco_) poner_entorno("GGML_CUDA_NO_PINNED_WEIGHTS", "1");
            else quitar_entorno("GGML_CUDA_NO_PINNED_WEIGHTS");
            if (!proc_.arrancar(programa, args, registro_, err)) return -4;
        }
        programa_ = programa;
        args_ = args;
        i_puerto_ = i_puerto;
        return esperar_listo(espera_s);
    }
    void conectar(const Proveedor & prov) {
        prov_ = &prov;
        Destino d;
        d.prov = prov_;
        d.modelo = "local";
        configurar(d, "", "http://127.0.0.1:" + std::to_string(puerto_) + "/v1", (uint32_t) (ctx_ * 0.9));
        ve_local_ = vision_;
    }
    void parar() { proc_.parar(); }

    void revivir() {
        if (args_.empty() || proc_.vivo() || prov_ == nullptr) return;
        const std::string por_que = cola_registro(registro_, 6, true);
        std::printf("\n%s⚡ %s had closed%s%s: starting it again…%s\n", AMARILLO, prov_->nombre, por_que.empty() ? "" : " (",
                    por_que.empty() ? "" : (cortar(por_que, 160) + ")").c_str(), RESET);
        std::fflush(stdout);
        std::string err;
        if (arrancar(programa_, args_, i_puerto_, 1800, err) == 1) conectar(*prov_);
    }

    // 1 listo · -1 el servidor se cerró · -2 Ctrl+C · -3 no respondió a tiempo
    int esperar_listo(int espera_s) {
        const auto t0 = std::chrono::steady_clock::now();
        const std::string url = "http://127.0.0.1:" + std::to_string(puerto_) + "/health";
        int dicho = -2;
        const bool en_terminal = g_color && !g_al_cargar;
        const auto listo = [&](int r) {
            if (en_terminal && dicho >= 4) { std::printf("\r\x1b[K"); std::fflush(stdout); }
            return r;
        };
        while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < espera_s) {
            if (hay_que_parar()) return listo(-2);
            if (!proc_.vivo()) return listo(-1);
            const int van = (int) std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            if (van >= dicho + 2) {
                dicho = van;
                const std::string donde = paso(), cuanto = van >= 120 ? fmt("%d min", van / 60) : fmt("%d s", van);
                const std::string va = (donde.empty() ? fase_ : fase_ + ": " + donde) + (van > 0 ? " · " + cuanto : "");
                if (g_avance_carga) g_avance_carga(va);
                if (g_al_cargar) g_al_cargar(va);
                else if (en_terminal && van >= 4) {
                    std::printf("\r\x1b[K%s      ⏳ %s%s%s", TENUE, donde.c_str(), ((donde.empty() ? "" : " · ") + cuanto).c_str(), RESET);
                    std::fflush(stdout);
                }
            }
            std::string e2;
            FILE * f = abrir_curl("GET", url, {"Accept: application/json"}, nullptr, e2);
            if (f) {
                std::string linea;
                int http = 0;
                while (leer_linea_tubo(f, linea))
                    if (linea.rfind("[[HTTP ", 0) == 0) http = std::atoi(linea.c_str() + 7);
                cerrar_curl(f);
                if (http == 200) return listo(1);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }
        return listo(-3);
    }

    // ⚡ Un borrador que casi nunca acierta hace trabajar de más: se deja de usar la próxima vez que se abra el modelo.
    void vigilar_borrador(int propuestos, int aceptados) {
        if (nota_dflash_.empty() || propuestos <= 0) return;
        propuestos_ += propuestos;
        aceptados_ += aceptados;
        if (propuestos_ < 600 || aceptados_ * 10 >= propuestos_) return;
        std::string t;
        nlohmann::json j = nlohmann::json::object();
        if (leer_archivo(nota_dflash_, t)) try { j = nlohmann::json::parse(t); } catch (const std::exception &) {}
        j["lento"] = true;
        (void) escribir_archivo(nota_dflash_, j.dump(2));
        nota_dflash_.clear();
    }
    static bool hay_nvidia(const Equipo & e) {
        for (const auto & g : e.gpus)
            if (!g.integrada && (g.fabricante == Fabricante::NVIDIA || contiene(minus(g.descripcion), "nvidia"))) return true;
        return false;
    }

    ProcesoHijo proc_;
    bool sin_cuda_ = false;  // que no vea las NVIDIA (ver EsconderCuda)
    bool de_disco_ = false;  // lo que no cabe en la gráfica se lee de su archivo (no se copia a la RAM)
    const Proveedor * prov_ = nullptr;
    fs::path programa_, registro_;
    std::vector<std::string> args_;  // los del arranque que funcionó (para volver a arrancarlo)
    size_t i_puerto_ = 0;
    int puerto_ = 0;
    uint32_t ctx_ = 0;
    bool vision_ = false;
    std::string espec_, aviso_, aviso_gpu_, desc_;
    std::string clave_vel_;  // (vacía: no se apunta la velocidad)
    int medidas_ = 0;
    fs::path nota_dflash_;  // dónde apuntar que su borrador DFlash no acierta (vacío: no se está usando)
    long propuestos_ = 0, aceptados_ = 0;
    std::string fase_;  // lo que se cuenta mientras arranca
    virtual std::string paso() const { return ""; }  // y por dónde va, si el motor lo dice
};

// ⚡ ik_llama.cpp entero, en este equipo.
class MotorIk : public MotorLocal {
  public:
    // ¿Ya se vio que esta versión no puede con este modelo?  Por qué, o vacío.
    static std::string no_puede(const InfoModelo & m) { return recordar(m, "ik", kIkVersion, "modelo"); }
    bool cargar(const InfoModelo & m, const Plan & p, const Equipo & e, std::string & err, const OpcionesIk & o = {}) {
        if (!ik_servidor_disponible(&err)) return false;
        muestreo_de_familia(muestreo, m.arch);  // 🔁 (Qwen: presence_penalty 1.5 contra los bucles)
        esfuerzos_ = m.esfuerzos;
        ctx_ = std::max<uint32_t>(2048, p.cp.n_ctx > 0 ? p.cp.n_ctx : 8192);
        const int hilos = std::max(1, (int) (p.cp.n_threads > 0 ? p.cp.n_threads : e.nucleos));
        registro_ = carpeta_datos() / "registros" / "ik-servidor.log";
        // La gráfica, solo si ik_llama.cpp se compiló con CUDA y hay una NVIDIA (ik_llama.cpp no mantiene Vulkan).
        const bool nvidia = hay_nvidia(e);
        const bool hay_gpu = o.gpu && nvidia && ik_servidor_con_gpu();
        sin_cuda_ = !o.gpu || !nvidia;
        if (o.gpu && nvidia && !ik_servidor_con_gpu())
            aviso_gpu_ = "ik_llama.cpp runs on the CPU only: to use your NVIDIA, install the CUDA Toolkit (winget install Nvidia.CUDA) and "
                         "run the installer again (or use Cece Gigant Model Motor, which uses it without CUDA: --engine gigant)";
        else if (o.gpu && !nvidia && e.gpus_a_mano && !e.gpus.empty())
            aviso_gpu_ = "ik_llama.cpp only uses NVIDIA cards, so with the one you chose (" + nombre_gpu(e.gpus[0]) + ") this model runs on the CPU. "
                         "Cece Gigant Model Motor can use it: --engine gigant";
        else if (hay_gpu && e.gpus_a_mano) {  // (de las elegidas, las que este motor no usa)
            std::string otras;
            for (const auto & g : e.gpus) if (g.fabricante != Fabricante::NVIDIA) otras += (otras.empty() ? "" : " and the ") + nombre_gpu(g);
            if (!otras.empty()) aviso_gpu_ = "ik_llama.cpp only uses NVIDIA cards: this time the model goes without the " + otras + (o.magnitude ? ". To share it: --engine gigant-only" : "");
        }
        // Su caché de prompts en la RAM: 8 GB de serie, demasiado con 16 GB.  Un octavo de la RAM, como mucho 4 GB.
        uint64_t cache_mb = std::max<uint64_t>(256, std::min<uint64_t>(4096, e.ram_total / 8 / (1024 * 1024)));
        // ⚡ DFlash-2 si el modelo tiene el suyo y aquí no va peor con él; si no, su cabeza MTP.
        fs::path dflash = o.especulativa && !borrador::leer_nota(m).value("lento", false) ? borrador::instalado(m) : fs::path();
        if (!dflash.empty() && recordar(m, "ik", kIkVersion, "borrador") == ruta_txt(dflash.filename())) dflash.clear();  // (ya se vio que no puede con él)
        if (std::string pq; !dflash.empty() && !borrador::completar(m, dflash, pq)) {
            std::printf("%s   ⚠ ik_llama.cpp can't use %s: %s%s\n", AMARILLO, ruta_txt(dflash.filename()).c_str(), pq.c_str(), RESET);
            dflash.clear();
        }
        // 🎮 ¿Cabe entero en la gráfica?  Si no, cada mega de VRAM cuenta: lo que no entra lo calcula la CPU, que es la que frena.
        const bool gpu_justa = hay_gpu && (double) (m.bytes_total - m.bytes_tablas) * 1.05 + (double) m.kv_token * ctx_ + 1.0e9 > (double) vram_nvidia(e);
        // (Medido por turnos con Muse Glimmer 30B en una RTX de 8 GB: el sitio del borrador saca capas de la gráfica y no compensa:
        // 1,1–3,0 tok/s con él, 2,1–3,6 sin él, y lee la mitad de rápido.  Con «cece dflash MODELO» se usa igualmente.)
        if (!dflash.empty() && gpu_justa && !m.es_moe() && !borrador::leer_nota(m).value("siempre", false)) {
            std::printf("%s   ⚡ Without DFlash-2: the model doesn't fit in the graphics card and that space is worth more for the model itself%s\n", TENUE, RESET);
            dflash.clear();
        }
        const borrador::Cabecera cab = dflash.empty() ? borrador::Cabecera{} : borrador::leer(dflash);
        // 📖 Tu diccionario Engram, también para ik_llama.cpp: lo más reciente (chats, código, documentos) como corpus de
        // su borrador por sufijos (lo trocea con el tokenizador del modelo).  Pequeño: el árbol vive en la RAM.
        const fs::path corpus = o.especulativa ? preparar_corpus_ik() : fs::path();
        // Intentos, de más a menos: con todo; sin el diccionario; sin especulativa; solo la CPU y lo básico.
        // ⚡ El primero, además, con los atajos de ik_llama.cpp que no cambian ningún número y escriben más rápido: Q, K y
        // V en un solo tensor (-mqkv) y, en los MoE, up y gate de los expertos juntos (-muge).  Si no arranca así, sin ellos.
        // 🏎️ -rtr: los pesos de la CPU, recolocados en la RAM para leerlos de seguido (medido aquí: +25 % escribiendo y +10 %
        // leyendo).  Son los mismos pesos con otro orden de sumas.  Necesita el modelo entero en la RAM (sin mmap) y solo
        // va sin gráfica: con ella, los pesos recolocados ya no pueden leer el prompt en la gráfica.
        const char * sin_rtr = std::getenv("CECE_IK_SIN_RTR");
        const bool recolocar = !(sin_rtr && *sin_rtr && *sin_rtr != '0') && !m.engram && e.ram_libre > 0 &&
                               (double) m.bytes_total * 1.15 + 1.5e9 + (double) cache_mb * 1048576.0 < (double) e.ram_libre;
        enum Adivino { NINGUNO = 0, MTP = 1, DFLASH = 2 };
        const int con_mtp = o.especulativa && m.capas_mtp > 0 ? MTP : NINGUNO, mejor_esp = dflash.empty() ? con_mtp : (int) DFLASH;
        struct Intento { bool gpu; int esp; bool dicc, rapido, kv8 = true; };
        bool con_vision = o.vision && !m.mmproj.empty() && recordar(m, "ik", kIkVersion, "vision").empty();
        std::vector<Intento> intentos;
        auto anadir = [&](Intento x) {
            for (const auto & y : intentos)
                if (y.gpu == x.gpu && y.esp == x.esp && y.dicc == x.dicc && y.rapido == x.rapido && y.kv8 == x.kv8) return;
            intentos.push_back(x);
        };
        // 💾 Esos atajos copian los pesos en la RAM (ik_llama.cpp apaga el mmap).  Si el modelo no cabe, no van: con mmap,
        // lo que no cabe se lee del SSD; sin él, el sistema se quedaría sin memoria.
        const double sitio = (double) e.ram_libre + (hay_gpu ? (double) vram_nvidia(e) : 0.0);
        en_ssd_ = std::getenv("CECE_PRUEBA_SIN_SITIO") ||
                  (e.ram_libre > 0 && (double) m.bytes_total * 1.05 + 1.5e9 + (double) cache_mb * 1048576.0 > sitio);
        // 👁 La visión de algunos modelos pesa gigas (Muse Glimmer: 3,9 GB).  Si con ella no cabe todo, primero el texto: se abre con
        // ella cuando llega una imagen.
        std::error_code ec_vis;
        const uint64_t peso_vision = con_vision ? (uint64_t) fs::file_size(m.mmproj, ec_vis) : 0;
        if (con_vision && !o.vision_obligada && !ec_vis && e.ram_libre > 0 && peso_vision > 1500000000ull &&
            (double) m.bytes_total * 1.05 + 1.5e9 + (double) peso_vision * 1.1 > sitio) {
            con_vision = false;
            std::printf("%s   👁 Without vision for now: it takes %s more and it doesn't fit. If you send an image, the panel opens it with vision "
                        "(in the terminal: --vision always).%s\n", TENUE, gb(peso_vision).c_str(), RESET);
        }
        if (en_ssd_) cache_mb = 256;  // (la RAM, para los pesos)
        const bool atajos = !en_ssd_ && !std::getenv("CECE_IK_SIN_ATAJOS");
        // (ik_llama.cpp no sabe juntar DFlash con el diccionario: con DFlash va él solo)
        if (mejor_esp == DFLASH) {
            anadir({hay_gpu, DFLASH, false, atajos});
            anadir({hay_gpu, DFLASH, false, false});
        }
        anadir({hay_gpu, con_mtp, !corpus.empty(), atajos});
        anadir({hay_gpu, con_mtp, !corpus.empty(), false});
        anadir({hay_gpu, con_mtp, false, false});
        anadir({hay_gpu, NINGUNO, false, false});
        anadir({false, NINGUNO, false, false});
        if (m.kv_en_8 && !p.kv16) anadir({false, NINGUNO, false, false, false});  // (por si algún modelo no admite la memoria en 8 bits)
        fs::path programa = ruta_servidor_ik(), otro = ik_servidor_mas_nuevo();
        for (size_t intento = 0; intento < intentos.size(); ++intento) {
            const bool con_gpu = intentos[intento].gpu, con_dicc = intentos[intento].dicc;
            const int con_esp = intentos[intento].esp;
            std::vector<std::string> args = {"-m", ruta_txt(m.archivos.at(0)), "--host", "127.0.0.1", "--port", "0", "-c", std::to_string(ctx_),
                                             "-t", std::to_string(hilos), "-np", "1", "-fa", "on", "--jinja", "--alias", "local",
                                             "--reasoning-format", "deepseek"};
            if (p.cp.n_threads_batch > 0) { args.push_back("-tb"); args.push_back(std::to_string(p.cp.n_threads_batch)); }
            if (e.ram_total > 0) { args.push_back("--cache-ram"); args.push_back(std::to_string(cache_mb)); }
            if (intentos[intento].rapido) {
                args.push_back("-mqkv");
                if (m.es_moe()) args.push_back("-muge");
                if (!con_gpu && recolocar) args.push_back("-rtr");
            }
            if (con_gpu) {
                args.push_back("-ngl"); args.push_back("999"); args.push_back("--fit");
                if (const std::string d = cuda_elegidas(e); !d.empty()) {
                    args.insert(args.end(), {"-dev", d});
                    if (con_esp == DFLASH) args.insert(args.end(), {"-devd", d});
                }
                // Lo que «--fit» deja libre: algo para el escritorio y sitio para el borrador y la visión, que se cargan después
                // (él no cuenta con ellos: llenaba la gráfica y el borrador tiraba el servidor).
                std::error_code ec2;
                uint64_t aparte = 0;
                if (con_esp == DFLASH) aparte += (uint64_t) ((double) fs::file_size(dflash, ec2) * 1.05) + 120000000ull;
                if (con_vision && intento + 1 < intentos.size() && !vision_en_cpu(peso_vision, e)) aparte += (uint64_t) ((double) peso_vision * 1.05) + 500000000ull;
                args.push_back("--fit-margin"); args.push_back(std::to_string((gpu_justa ? 400 : 1024) + aparte / 1048576));
                // (La conversación, en 8 bits: la mitad.  Con «precision strict» o --kv f16, en 16, como se pidió.)
                if (gpu_justa && p.cp.type_k == GGML_TYPE_Q8_0) args.insert(args.end(), {"-ctk", "q8_0", "-ctv", "q8_0"});
            } else {  // (nada en la gráfica: el borrador tampoco)
                args.insert(args.end(), {"-ngl", "0", "-ngld", "0"});
                // 🧠 La conversación, en 8 bits: la mitad de RAM y, con textos largos, el doble de rápido leyendo (medido con
                // 24.000 tokens).
                if (m.kv_en_8 && !p.kv16 && intentos[intento].kv8) args.insert(args.end(), {"-ctk", "q8_0", "-ctv", "q8_0"});
            }
            // 📖 La tabla Engram (Qwen4, DeepSeek V4.1…) es un diccionario enorme: se queda en el SSD y se lee solo la fila de cada n-grama;
            // ni en la VRAM ni entera en la RAM.  (Antes, con «-ot», que no se puede juntar con «--fit»: la gráfica no se usaba nunca.)
            if (m.engram) args.push_back("--defer-ple");
            // (Calentar es pasar por todos los expertos: con lo que no cabe en la RAM, leer el modelo entero del disco antes de empezar.)
            if (en_ssd_) args.push_back("--no-warmup");
            vision_ = con_vision && intento + 1 < intentos.size();
            if (vision_) {
                args.push_back("--mmproj"); args.push_back(ruta_txt(m.mmproj));
                // (mirar una captura entera con la CPU tarda minutos: a 896 píxeles de lado tarda la mitad y se sigue leyendo)
                lado_imagen_ = !con_gpu || vision_en_cpu(peso_vision, e) ? 896 : 0;
                if (con_gpu && vision_en_cpu(peso_vision, e)) args.push_back("--no-mmproj-offload");
            }
            espec_.clear();
            // (el diccionario primero: propone solo cuando lo escrito coincide; si no, la cabeza MTP)
            if (con_dicc) { args.insert(args.end(), {"--spec-type", etapa_sufijo(corpus)}); espec_ = "📖 dictionary"; }
            nota_dflash_.clear();
            if (con_esp == DFLASH) {
                // Cuántos tokens propone lo va midiendo ik_llama.cpp mientras escribe: si en este equipo (o con este texto) no
                // compensa, propone menos o nada.
                args.insert(args.end(), {"-md", ruta_txt(dflash), "--spec-type", fmt("dflash:n_max=%d", std::clamp(cab.bloque - 1, 1, 7)), "--spec-autotune"});
                // El de Qwen4 35B lee la entrada de la atención de cada capa, y no todos los archivos lo dicen.
                std::string del_borrador = con_gpu ? "--fit-margin 100" : "";
                if (empieza(m.arch, "qwen4") && contiene(normalizar(m.base + m.nombre + ruta_txt(m.archivos[0].filename())), "qwen435b") &&
                    cab.toma != "attn_input" && cab.toma != "output")
                    del_borrador += (del_borrador.empty() ? "" : " ") + std::string("--override-kv ") + cab.arch + ".target_tap=str:attn_input";
                if (!del_borrador.empty()) args.insert(args.end(), {"--draft-params", del_borrador});
                espec_ += (espec_.empty() ? "" : " + ") + std::string(cab.v2 ? "DFlash-2" : "DFlash");
                if (con_mtp != NINGUNO) nota_dflash_ = borrador::nota(m);  // (tiene otra cosa que probar)
                propuestos_ = aceptados_ = 0;
            } else if (con_esp == MTP) {
                args.insert(args.end(), {"--spec-type", "mtp"});
                espec_ += (espec_.empty() ? "" : " + ") + std::string("the model's MTP");
            }
            std::printf("%s   ⚡ ik_llama.cpp loading the model%s%s%s…%s\n", TENUE, con_gpu ? " (GPU + RAM)" : " (CPU)",
                        espec_.empty() ? "" : (" · speculative " + espec_).c_str(), vision_ ? " · 👁 vision" : "", RESET);
            std::fflush(stdout);
            fase_ = std::string("⚡ Opening the model with ik_llama.cpp") + (en_ssd_ ? " (what doesn't fit is read from the SSD)" : "");
            de_disco_ = en_ssd_ && con_gpu;
            const int r = arrancar(programa, args, 5, o.espera_s, err);
            if (r == 1) { gpu_ = con_gpu; break; }
            if (r == -4) return false;
            if (r == -2) { parar(); err = "loading interrupted"; return false; }
            const std::string por_que = cola_registro(registro_);
            parar();
            // Si no sabe leer el modelo (arquitectura o tokenizador que no conoce), no sirve probar de otra manera.
            const std::string pq = minus(cola_registro(registro_, 6, false, 20000));  // (entero: la causa puede venir detrás de otros avisos)
            if (!otro.empty() && r == -1 && (contiene(pq, "unknown") || contiene(pq, "chat template") || contiene(pq, "chat_templates") || contiene(pq, "error loading model"))) {
                std::printf("%s   ⚠ Your ik_llama.cpp with CUDA is from an older version and can't read this model: the new one opens it with the CPU. "
                            "Run the installer again to update it.%s\n", AMARILLO, RESET);
                programa = otro;
                otro.clear();
                for (auto & x : intentos) x.gpu = false;
                --intento;
                continue;
            }
            // ⚡ El borrador se carga después del modelo: si llegó hasta ahí, la culpa es suya y el modelo está bien.
            std::string todo;
            const bool fue_el_borrador = con_esp == DFLASH && leer_archivo(registro_, todo) && contiene(todo, "loading draft model");
            if (fue_el_borrador && r == -1) apuntar_no(m, "ik", kIkVersion, "borrador", ruta_txt(dflash.filename()));
            // 👁 Si lo que no entiende es la visión del modelo, se abre sin ella: lo demás no tiene la culpa.
            if (vision_ && r == -1 && (contiene(pq, "clip_init") || contiene(pq, "projector") || contiene(pq, "mmproj") || contiene(pq, "mtmd"))) {
                std::printf("%s   👁 ik_llama.cpp can't use this model's vision (%s): opening it without vision%s\n", AMARILLO, cortar(por_que, 160).c_str(), RESET);
                if (contiene(pq, "unknown projector")) apuntar_no(m, "ik", kIkVersion, "vision", cortar(por_que, 200));
                con_vision = false;
                --intento;
                continue;
            }
            const bool plantilla = contiene(pq, "chat template") || contiene(pq, "common_chat_templates_init");
            const bool no_lo_lee = !fue_el_borrador && (contiene(pq, "unknown model architecture") || contiene(pq, "unknown tokenizer") || plantilla ||
                                                        contiene(pq, "error loading model vocabulary") || contiene(pq, "error loading model architecture") ||
                                                        contiene(pq, "invalid magic") || contiene(pq, "failed to read magic"));
            if (no_lo_lee && r == -1) apuntar_no(m, "ik", kIkVersion, "modelo", plantilla ? "it can't read its chat template" : cortar(por_que, 200));
            if (intento + 1 >= intentos.size() || r == -3 || no_lo_lee) {
                err = "ik_llama.cpp couldn't load the model" + (por_que.empty() ? std::string() : ": " + por_que) + " (log: " + ruta_txt(registro_) + ")";
                return false;
            }
            // Si no fue el borrador, son los atajos, y no se vuelven a probar.
            if (intentos[intento].rapido && !fue_el_borrador)
                for (size_t k = intento + 1; k < intentos.size(); ++k) intentos[k].rapido = false;
            size_t s = intento + 1;
            const auto repetido = [&](size_t k) {
                for (size_t q = 0; q < k; ++q)
                    if (intentos[q].gpu == intentos[k].gpu && intentos[q].esp == intentos[k].esp && intentos[q].dicc == intentos[k].dicc && intentos[q].rapido == intentos[k].rapido && intentos[q].kv8 == intentos[k].kv8) return true;
                return false;
            };
            while (s + 1 < intentos.size() && ((fue_el_borrador && intentos[s].esp == DFLASH) || repetido(s))) ++s;
            const Intento & sig = intentos[s];
            std::printf("%s   ⚠ ik_llama.cpp didn't start like that (%s): trying %s%s\n", AMARILLO, cortar(por_que, 200).c_str(),
                        sig.esp != con_esp && con_esp == DFLASH ? (sig.esp == MTP ? "with its MTP head instead of DFlash" : "without DFlash") : sig.rapido != intentos[intento].rapido ? "without the shortcuts" : sig.dicc != con_dicc ? "without the dictionary" : sig.esp != con_esp ? "without speculative decoding" : !sig.kv8 && !con_gpu ? "with the conversation in 16 bits" : "with the CPU only", RESET);
            intento = s - 1;
        }
        conectar(proveedor_ik());
        desc_ = "ik_llama.cpp " + std::string(kIkVersion) + " (reads and writes) · " + m.arch + " · " + m.tipo_principal + " · context " + std::to_string(ctx_) +
                (gpu_ ? " · GPU + RAM" : " · CPU") + (en_ssd_ ? " · what doesn't fit, from the SSD" : "") + (espec_.empty() ? "" : " · speculative " + espec_) +
                (vision_ ? " · 👁 sees images" : "") + (m.engram ? " · 📖 Engram on the SSD" : "");
        return true;
    }

  private:
    bool gpu_ = false, en_ssd_ = false;

    // 🎮 ik_llama.cpp solo usa las NVIDIA: su memoria libre (la de una Radeon elegida a la vez no cuenta para él).
    static uint64_t vram_nvidia(const Equipo & e) {
        uint64_t s = 0;
        for (const auto & g : e.gpus) if (!g.integrada && g.fabricante == Fabricante::NVIDIA) s += g.libre;
        return s;
    }
    // Las que eligió el usuario, como las llama CUDA («CUDA1»).  Vacío: todas las NVIDIA, que es lo normal.
    static std::string cuda_elegidas(const Equipo & e) {
        if (!e.gpus_a_mano) return "";
        size_t hay = 0, van = 0;
        std::string r;
        for (const auto & g : e.vistas) hay += g.nombres.count("CUDA");
        for (const auto & g : e.gpus)
            if (const auto it = g.nombres.find("CUDA"); it != g.nombres.end()) { r += (r.empty() ? "" : ",") + it->second; ++van; }
        return van < hay ? r : "";
    }
    // Un proyector de imágenes grande no se come la gráfica: mirar una foto con la CPU cuesta unos segundos; escribir con medio
    // modelo fuera de la gráfica, siempre.
    static bool vision_en_cpu(uint64_t peso, const Equipo & e) { return (double) peso > (double) vram_nvidia(e) * 0.2; }

    // El corpus para su borrador por sufijos: lo más reciente del diccionario (64 KB), en JSON (una lista de textos).
    static fs::path preparar_corpus_ik() {
        Engram & en = Engram::global();
        if (!en.activo()) return {};
        const std::vector<std::string> t = en.recientes(64 * 1024);
        if (t.empty()) return {};
        const fs::path f = en.carpeta() / "ik-corpus.json";
        nlohmann::json j = nlohmann::json::array();
        for (const auto & x : t) j.push_back(x);
        if (!escribir_archivo(f, j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace))) return {};
        return f;
    }
    // --spec-type suffix:… con la ruta entre comillas (las barras, comas y comillas, escapadas).
    static std::string etapa_sufijo(const fs::path & corpus) {
        std::string r;
        for (char c : ruta_txt(corpus)) {
            if (c == '\\' || c == '\'' || c == ',' || c == '"') r += '\\';
            r += c;
        }
        return "suffix:n_max=16,suffix_min_match_len=4,suffix_max_depth=16,suffix_corpus='" + r + "'";
    }
};

}  // namespace cece
