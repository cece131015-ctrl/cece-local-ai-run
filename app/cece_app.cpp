// cece_app.cpp - 🪟 Cece: la app de Windows.  Una ventana con el panel (chat, modelos, agentes, descargas...) sin
// navegador: arranca el motor (cece-local-ai-run servir) en segundo plano, espera a que esté listo y lo enseña con
// WebView2 (el motor de Edge que ya trae Windows 10 y 11).  Al cerrar, para el motor de forma ordenada (guarda el
// contexto en el disco).  Icono en la bandeja con lo de siempre a mano.
//
//   cece-app.exe                 abre la ventana (si ya estaba abierta, la trae delante)
//   cece-app.exe --puerto 8081   en otro puerto
//
// Si ya hay un «cece servir» en el 8080 (de una terminal, por ejemplo), se usa ese y no se arranca otro.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <dwmapi.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winhttp.h>

#include "WebView2.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "reabrir.hpp"

#ifndef CECE_VERSION
#define CECE_VERSION "?"
#endif

namespace {

constexpr wchar_t kClase[] = L"CeceAppVentana";
constexpr UINT WM_MOTOR = WM_APP + 1;      // wParam: 1 listo · 0 no arrancó
constexpr UINT WM_BANDEJA = WM_APP + 2;    // clics en el icono de la bandeja
constexpr UINT ID_MOSTRAR = 1001, ID_NAVEGADOR = 1002, ID_MODELOS = 1003, ID_REGISTRO = 1004, ID_REINICIAR = 1005, ID_SALIR = 1006;

// ---------------------------------------------------------------- utilidades
std::wstring ancho(const std::string & s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), w.data(), n);
    return w;
}
std::string estrecho(const std::wstring & w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int) w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int) w.size(), s.data(), n, nullptr, nullptr);
    return s;
}
std::wstring entorno(const wchar_t * n) {
    wchar_t b[32768];
    const DWORD k = GetEnvironmentVariableW(n, b, 32768);
    return k > 0 && k < 32768 ? std::wstring(b, k) : std::wstring();
}
std::wstring carpeta_programa() {
    wchar_t b[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(nullptr, b, MAX_PATH * 4);
    std::wstring p(b, n);
    const size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? L"." : p.substr(0, i);
}
// La misma carpeta de datos que el programa: CECE_HOME o %LOCALAPPDATA%\cece-local-ai.
std::wstring carpeta_datos() {
    const std::wstring h = entorno(L"CECE_HOME");
    if (!h.empty()) return h;
    return entorno(L"LOCALAPPDATA") + L"\\cece-local-ai";
}
bool existe(const std::wstring & p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
void crear_carpeta(const std::wstring & p) { SHCreateDirectoryExW(nullptr, p.c_str(), nullptr); }
void abrir_externo(const std::wstring & que) { ShellExecuteW(nullptr, L"open", que.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }
std::wstring html_seguro(const std::string & s) {
    std::wstring r;
    for (wchar_t c : ancho(s)) {
        if (c == L'<') r += L"&lt;";
        else if (c == L'>') r += L"&gt;";
        else if (c == L'&') r += L"&amp;";
        else r += c;
    }
    return r;
}
std::string leer_cola(const std::wstring & archivo, size_t max = 4000) {
    HANDLE f = CreateFileW(archivo.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return "";
    LARGE_INTEGER t{};
    GetFileSizeEx(f, &t);
    const LONGLONG desde = t.QuadPart > (LONGLONG) max ? t.QuadPart - (LONGLONG) max : 0;
    LARGE_INTEGER d{};
    d.QuadPart = desde;
    SetFilePointerEx(f, d, nullptr, FILE_BEGIN);
    std::string s((size_t) (t.QuadPart - desde), '\0');
    DWORD leidos = 0;
    if (!s.empty()) ReadFile(f, s.data(), (DWORD) s.size(), &leidos, nullptr);
    CloseHandle(f);
    s.resize(leidos);
    // Sin los colores de la terminal (\x1b[...m).
    std::string r;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\x1b' && i + 1 < s.size() && s[i + 1] == '[') {
            size_t j = i + 2;
            while (j < s.size() && !((s[j] >= 'A' && s[j] <= 'Z') || (s[j] >= 'a' && s[j] <= 'z'))) ++j;
            i = j;
            continue;
        }
        r += s[i];
    }
    return r;
}

// GET http://127.0.0.1:puerto/ruta → código HTTP (0 si no responde) y cuerpo.
int http(const char * metodo, int puerto, const std::wstring & ruta, std::string * cuerpo, const std::wstring & cabeceras = L"", int ms = 2500,
         const std::string & envio = "") {
    int codigo = 0;
    HINTERNET s = WinHttpOpen(L"cece-app", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return 0;
    WinHttpSetTimeouts(s, ms, ms, ms, ms);
    HINTERNET c = WinHttpConnect(s, L"127.0.0.1", (INTERNET_PORT) puerto, 0);
    HINTERNET q = c ? WinHttpOpenRequest(c, ancho(metodo).c_str(), ruta.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0) : nullptr;
    if (q && WinHttpSendRequest(q, cabeceras.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : cabeceras.c_str(), cabeceras.empty() ? 0 : (DWORD) -1L,
                                envio.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID) envio.data(), (DWORD) envio.size(), (DWORD) envio.size(), 0) &&
        WinHttpReceiveResponse(q, nullptr)) {
        DWORD cod = 0, tam = sizeof cod;
        WinHttpQueryHeaders(q, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &cod, &tam, WINHTTP_NO_HEADER_INDEX);
        codigo = (int) cod;
        if (cuerpo) {
            cuerpo->clear();
            DWORD hay = 0;
            while (WinHttpQueryDataAvailable(q, &hay) && hay > 0 && cuerpo->size() < (1u << 20)) {
                std::string trozo(hay, '\0');
                DWORD leidos = 0;
                if (!WinHttpReadData(q, trozo.data(), hay, &leidos) || leidos == 0) break;
                cuerpo->append(trozo.data(), leidos);
            }
        }
    }
    if (q) WinHttpCloseHandle(q);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return codigo;
}
// ¿Hay un cece-local-ai-run sirviendo en ese puerto?
bool es_cece(int puerto) {
    std::string c;
    return http("GET", puerto, L"/health", &c, L"", 1500) == 200 && c.find("\"version\"") != std::string::npos &&
           c.find("\"modelos\"") != std::string::npos;
}
bool puerto_libre(int puerto) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((u_short) puerto);
    const bool ok = bind(s, (sockaddr *) &a, sizeof a) == 0;
    closesocket(s);
    return ok;
}
int otro_puerto() {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return 0;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int p = 0;
    int n = sizeof a;
    if (bind(s, (sockaddr *) &a, sizeof a) == 0 && getsockname(s, (sockaddr *) &a, &n) == 0) p = ntohs(a.sin_port);
    closesocket(s);
    return p;
}

// ---------------------------------------------------------------- manejadores COM de WebView2 (sin WRL)
template <class I, class... A>
class Manejador : public I {
  public:
    explicit Manejador(std::function<HRESULT(A...)> f) : f_(std::move(f)) {}
    virtual ~Manejador() = default;
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void ** p) override {
        if (p == nullptr) return E_POINTER;
#if defined(_MSC_VER)
        if (riid == IID_IUnknown || riid == __uuidof(I)) {
#else
        if (riid == IID_IUnknown) {
#endif
            *p = static_cast<I *>(this);
            AddRef();
            return S_OK;
        }
        *p = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE Invoke(A... a) override { return f_ ? f_(a...) : S_OK; }

  private:
    std::atomic<ULONG> ref_{1};
    std::function<HRESULT(A...)> f_;
};
// Crea el manejador, lo pasa a `usar` (que lo guarda con AddRef) y suelta la referencia propia.
template <class T> struct identidad { using tipo = T; };  // (la lambda no se deduce: los tipos van explícitos)
template <class I, class... A, class U>
HRESULT con_manejador(typename identidad<std::function<HRESULT(A...)>>::tipo f, U usar) {
    auto * h = new Manejador<I, A...>(std::move(f));
    const HRESULT r = usar(h);
    h->Release();
    return r;
}
std::wstring tomar(LPWSTR s) {
    std::wstring r = s ? s : L"";
    if (s) CoTaskMemFree(s);
    return r;
}

// ---------------------------------------------------------------- el motor (cece-local-ai-run servir)
struct Motor {
    PROCESS_INFORMATION pi{};
    HANDLE job = nullptr;
    int puerto = 8080;
    bool propio = false;        // lo arrancó la app (y lo para al salir)
    std::wstring token;          // el del panel (para pedirle que pare)
    std::wstring registro;
    std::string error;

    static std::wstring programa() {
        const std::wstring d = carpeta_programa();
        if (existe(d + L"\\cece-local-ai-run.exe")) return d + L"\\cece-local-ai-run.exe";
        return d + L"\\cece.exe";
    }
    bool vivo() const { return pi.hProcess && WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT; }
    // Se cerró sin que nadie se lo pidiera: con qué código salió, y su registro, guardado si se va a abrir otra vez.
    DWORD codigo_salida() const { DWORD c = 0; return pi.hProcess && GetExitCodeProcess(pi.hProcess, &c) ? c : 0; }
    void anotar_cierre(bool reabre) {
        char c[32];
        std::snprintf(c, sizeof c, "code 0x%08lX", codigo_salida());
        if (FILE * f = _wfopen(registro.c_str(), L"ab")) { const std::string n = Reabrir::nota(c, reabre); std::fwrite(n.data(), 1, n.size(), f); std::fclose(f); }
        if (reabre) {
            // (si algo que abrió el motor aún está cerrándose, tiene el registro cogido y no se deja mover: entonces, una copia)
            const std::wstring anterior = registro.substr(0, registro.size() - 4) + L"-anterior.log";
            if (!MoveFileExW(registro.c_str(), anterior.c_str(), MOVEFILE_REPLACE_EXISTING)) CopyFileW(registro.c_str(), anterior.c_str(), FALSE);
        }
        if (pi.hProcess) CloseHandle(pi.hProcess);
        pi = {};
    }

    // Arranca (o encuentra) el motor; vuelve cuando responde o cuando ya no va a responder.
    bool arrancar(int puerto_pedido, const std::atomic<bool> & cancelar) {
        error.clear();
        if (puerto_pedido <= 0 && es_cece(8080)) { puerto = 8080; propio = false; return true; }
        if (puerto_pedido > 0 && es_cece(puerto_pedido)) { puerto = puerto_pedido; propio = false; return true; }
        puerto = puerto_pedido > 0 ? puerto_pedido : (puerto_libre(8080) ? 8080 : otro_puerto());
        if (puerto <= 0) { error = "I can't find a free port on 127.0.0.1"; return false; }
        const std::wstring exe = programa();
        if (!existe(exe)) { error = "can't find " + estrecho(exe) + " (run the installer again)"; return false; }
        const std::wstring datos = carpeta_datos();
        crear_carpeta(datos + L"\\registros");
        registro = datos + L"\\registros\\app-motor.log";
        // Un token para el panel que conoce la app: con él le pide al motor que pare de forma ordenada.
        token.clear();
        GUID g;
        if (CoCreateGuid(&g) == S_OK) {
            wchar_t b[64];
            swprintf(b, 64, L"%08lx%04x%04x%02x%02x%02x%02x%02x%02x%02x%02x", g.Data1, g.Data2, g.Data3, g.Data4[0], g.Data4[1], g.Data4[2],
                     g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
            token = b;
        }
        SetEnvironmentVariableW(L"CECE_PANEL_TOKEN", token.c_str());
        SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
        HANDLE log = CreateFileW(registro.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
        STARTUPINFOW si{};
        si.cb = sizeof si;
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = nul;
        si.hStdOutput = log;
        si.hStdError = log;
        std::wstring linea = L"\"" + exe + L"\" servir --puerto " + std::to_wstring(puerto) + L" --sin-color";
        if (!job) {
            job = CreateJobObjectW(nullptr, nullptr);
            if (job) {  // si la app se cierra de golpe, el motor también
                JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
                li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_BREAKAWAY_OK;  // (el que pone a Cece al día puede salirse)
                SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li);
            }
        }
        pi = {};
        const BOOL ok = CreateProcessW(nullptr, linea.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, datos.c_str(), &si, &pi);
        if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
        if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
        SetEnvironmentVariableW(L"CECE_PANEL_TOKEN", nullptr);
        if (!ok) { error = "couldn't start the engine (error " + std::to_string(GetLastError()) + ")"; pi = {}; return false; }
        if (job) AssignProcessToJobObject(job, pi.hProcess);
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        pi.hThread = nullptr;
        propio = true;
        // Hasta 3 minutos (la primera vez revisa el equipo y deja listos los plugins).
        for (int i = 0; i < 360 && !cancelar.load(); ++i) {
            if (!vivo()) {
                error = "the engine closed while starting";
                return false;
            }
            if (es_cece(puerto)) return true;
            Sleep(500);
        }
        error = cancelar.load() ? "cancelado" : "the engine didn't answer in 3 minutes";
        return false;
    }

    // Parada ordenada (guarda el contexto en el disco); si no responde, a la fuerza.
    void parar() {
        if (!propio || !pi.hProcess) return;
        if (vivo() && !token.empty()) {
            http("POST", puerto, L"/api/apagar", nullptr, L"X-Cece-Token: " + token + L"\r\nContent-Type: application/json", 3000, "{}");
            WaitForSingleObject(pi.hProcess, 15000);
        }
        if (vivo()) TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hProcess);
        pi = {};
    }
};

// ---------------------------------------------------------------- la app
struct App {
    HINSTANCE inst = nullptr;
    HWND ventana = nullptr;
    HICON icono = nullptr, icono_peq = nullptr;
    ICoreWebView2Environment * entorno_wv = nullptr;
    ICoreWebView2Controller * ctrl = nullptr;
    ICoreWebView2 * web = nullptr;
    NOTIFYICONDATAW bandeja{};
    Motor motor;
    std::thread hilo;
    std::atomic<bool> cancelar{false};
    int puerto_pedido = 0;
    bool listo = false, fallo = false, sin_webview = false;
    Reabrir reabrir;

    std::wstring url() const { return L"http://127.0.0.1:" + std::to_wstring(motor.puerto) + L"/"; }

    // --- páginas propias (mientras arranca y si algo falla)
    static std::wstring pagina(const std::wstring & cuerpo) {
        return L"<!doctype html><html><head><meta charset='utf-8'><style>"
               L"html,body{margin:0;height:100%;background:#0f1117;color:#e7e9ee;font:15px 'Segoe UI',system-ui,sans-serif}"
               L".c{height:100%;display:flex;flex-direction:column;align-items:center;justify-content:center;gap:18px;padding:24px;box-sizing:border-box}"
               L".logo{width:84px;height:84px;border-radius:22px;background:linear-gradient(135deg,#7c5cff,#2fb5ff);display:flex;"
               L"align-items:center;justify-content:center;font:700 46px 'Segoe UI';color:#fff;box-shadow:0 10px 40px #7c5cff55}"
               L".g{width:34px;height:34px;border:3px solid #ffffff22;border-top-color:#8f7bff;border-radius:50%;animation:g 1s linear infinite}"
               L"@keyframes g{to{transform:rotate(360deg)}}.t{color:#9aa3b2}pre{max-width:900px;max-height:45vh;overflow:auto;background:#171a22;"
               L"border:1px solid #2a2f3a;border-radius:10px;padding:12px;font:12px Consolas,monospace;white-space:pre-wrap;color:#c9ced8}"
               L"button{background:#7c5cff;color:#fff;border:0;border-radius:9px;padding:9px 16px;font:600 14px 'Segoe UI';cursor:pointer;margin:0 4px}"
               L"button.s{background:#262b36}</style></head><body><div class='c'>" +
               cuerpo + L"</div></body></html>";
    }
    void ensenar_arranque() {
        if (web) web->NavigateToString(pagina(L"<div class='logo'>C</div><div class='g'></div><div>Starting the engine…</div>"
                                              L"<div class='t'>The first time takes a bit longer.</div>").c_str());
    }
    void ensenar_error() {
        if (!web) return;
        const std::string cola = leer_cola(motor.registro);
        web->NavigateToString(pagina(L"<div class='logo'>C</div><h2 style='margin:0'>The engine didn't start</h2><div class='t'>" +
                                     html_seguro(motor.error) + L"</div>" + (cola.empty() ? L"" : L"<pre>" + html_seguro(cola) + L"</pre>") +
                                     L"<div><button onclick=\"chrome.webview.postMessage('reiniciar')\">Try again</button>"
                                     L"<button class='s' onclick=\"chrome.webview.postMessage('registro')\">See the log</button></div>")
                                  .c_str());
    }
    void ir_al_panel() {
        if (web) web->Navigate(url().c_str());
    }

    // --- el motor, en otro hilo (la ventana sigue viva mientras arranca)
    void arrancar_motor() {
        if (hilo.joinable()) hilo.join();
        listo = fallo = false;
        cancelar = false;
        ensenar_arranque();
        hilo = std::thread([this] {
            const bool ok = motor.arrancar(puerto_pedido, cancelar);
            PostMessageW(ventana, WM_MOTOR, ok ? 1 : 0, 0);
        });
    }
    // 🔁 El motor se cerró de golpe: otra vez, en el mismo puerto y sin quitar el panel (la página espera y sigue sola).
    void reabrir_motor() {
        if (hilo.joinable()) hilo.join();
        listo = fallo = false;
        cancelar = false;
        hilo = std::thread([this, antes = motor.puerto] {
            const bool ok = motor.arrancar(antes, cancelar) || (!cancelar.load() && motor.arrancar(puerto_pedido, cancelar));
            PostMessageW(ventana, WM_MOTOR, ok ? 1 : 0, ok && motor.puerto == antes ? 1 : 0);
        });
    }
    void reiniciar_motor() {
        cancelar = true;
        if (hilo.joinable()) hilo.join();
        motor.parar();
        arrancar_motor();
    }

    // --- WebView2
    void crear_webview() {
        const std::wstring datos = carpeta_datos() + L"\\app\\webview";
        crear_carpeta(datos);
        // 🎮 El panel se dibuja con la CPU: es texto y barras, y así la memoria de la gráfica queda para el modelo.
        if (!GetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", nullptr, 0))
            SetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", L"--disable-gpu");
        const HRESULT hr = con_manejador<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, HRESULT, ICoreWebView2Environment *>(
            [this](HRESULT r, ICoreWebView2Environment * env) -> HRESULT {
                if (FAILED(r) || !env) { sin_navegador_integrado(); return S_OK; }
                entorno_wv = env;
                entorno_wv->AddRef();
                return con_manejador<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, HRESULT, ICoreWebView2Controller *>(
                    [this](HRESULT r2, ICoreWebView2Controller * c) -> HRESULT {
                        if (FAILED(r2) || !c) { sin_navegador_integrado(); return S_OK; }
                        preparar_webview(c);
                        return S_OK;
                    },
                    [this](ICoreWebView2CreateCoreWebView2ControllerCompletedHandler * h) { return entorno_wv->CreateCoreWebView2Controller(ventana, h); });
            },
            [&](ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler * h) {
                return CreateCoreWebView2EnvironmentWithOptions(nullptr, datos.c_str(), nullptr, h);
            });
        if (FAILED(hr)) sin_navegador_integrado();
    }
    void preparar_webview(ICoreWebView2Controller * c) {
        ctrl = c;
        ctrl->AddRef();
        ctrl->get_CoreWebView2(&web);
        // Fondo oscuro desde el principio (sin el destello blanco).
        ICoreWebView2Controller2 * c2 = nullptr;
        if (SUCCEEDED(ctrl->QueryInterface(IID_PPV_ARGS(&c2))) && c2) {
            COREWEBVIEW2_COLOR fondo{255, 15, 17, 23};
            c2->put_DefaultBackgroundColor(fondo);
            c2->Release();
        }
        ICoreWebView2Settings * s = nullptr;
        if (web && SUCCEEDED(web->get_Settings(&s)) && s) {
            s->put_IsStatusBarEnabled(FALSE);
            s->put_AreDevToolsEnabled(FALSE);
            s->put_IsWebMessageEnabled(TRUE);
            s->put_IsZoomControlEnabled(TRUE);
            s->Release();
        }
        EventRegistrationToken t{};
        // Los enlaces que abrirían otra ventana van al navegador de siempre.
        con_manejador<ICoreWebView2NewWindowRequestedEventHandler, ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *>(
            [](ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs * a) -> HRESULT {
                LPWSTR u = nullptr;
                a->get_Uri(&u);
                const std::wstring uri = tomar(u);
                a->put_Handled(TRUE);
                if (uri.rfind(L"http://", 0) == 0 || uri.rfind(L"https://", 0) == 0) abrir_externo(uri);
                return S_OK;
            },
            [&](ICoreWebView2NewWindowRequestedEventHandler * h) { return web->add_NewWindowRequested(h, &t); });
        // Dentro de la ventana, solo el panel: lo de fuera, en el navegador.
        con_manejador<ICoreWebView2NavigationStartingEventHandler, ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *>(
            [this](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs * a) -> HRESULT {
                LPWSTR u = nullptr;
                a->get_Uri(&u);
                const std::wstring uri = tomar(u);
                const std::wstring base = L"http://127.0.0.1:" + std::to_wstring(motor.puerto) + L"/";
                if (uri.rfind(base, 0) == 0 || uri.rfind(L"data:", 0) == 0 || uri.rfind(L"about:", 0) == 0) return S_OK;
                a->put_Cancel(TRUE);
                if (uri.rfind(L"http://", 0) == 0 || uri.rfind(L"https://", 0) == 0) abrir_externo(uri);
                return S_OK;
            },
            [&](ICoreWebView2NavigationStartingEventHandler * h) { return web->add_NavigationStarting(h, &t); });
        // 🎤 El micrófono, solo para el panel de Cece (que lo enciende con su botón); lo demás, como lo decida WebView2.
        con_manejador<ICoreWebView2PermissionRequestedEventHandler, ICoreWebView2 *, ICoreWebView2PermissionRequestedEventArgs *>(
            [this](ICoreWebView2 *, ICoreWebView2PermissionRequestedEventArgs * a) -> HRESULT {
                LPWSTR u = nullptr;
                a->get_Uri(&u);
                const std::wstring uri = tomar(u);
                COREWEBVIEW2_PERMISSION_KIND que = COREWEBVIEW2_PERMISSION_KIND_UNKNOWN_PERMISSION;
                a->get_PermissionKind(&que);
                if (que == COREWEBVIEW2_PERMISSION_KIND_MICROPHONE && uri.rfind(L"http://127.0.0.1:" + std::to_wstring(motor.puerto) + L"/", 0) == 0)
                    a->put_State(COREWEBVIEW2_PERMISSION_STATE_ALLOW);
                return S_OK;
            },
            [&](ICoreWebView2PermissionRequestedEventHandler * h) { return web->add_PermissionRequested(h, &t); });
        // Botones de las páginas propias.
        con_manejador<ICoreWebView2WebMessageReceivedEventHandler, ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *>(
            [this](ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs * a) -> HRESULT {
                LPWSTR m = nullptr;
                if (FAILED(a->TryGetWebMessageAsString(&m))) return S_OK;
                const std::wstring msg = tomar(m);
                if (msg == L"reiniciar") reiniciar_motor();
                else if (msg == L"registro") abrir_externo(motor.registro);
                else if (msg == L"navegador") abrir_externo(url());
                return S_OK;
            },
            [&](ICoreWebView2WebMessageReceivedEventHandler * h) { return web->add_WebMessageReceived(h, &t); });
        // El título de la ventana: el de la página (si lo tiene) con «Cece».
        con_manejador<ICoreWebView2DocumentTitleChangedEventHandler, ICoreWebView2 *, IUnknown *>(
            [this](ICoreWebView2 * w, IUnknown *) -> HRESULT {
                LPWSTR x = nullptr;
                w->get_DocumentTitle(&x);
                std::wstring t2 = tomar(x);
                if (t2.empty() || t2.rfind(L"data:", 0) == 0 || t2.rfind(L"about:", 0) == 0) t2 = L"Cece";
                else if (t2.find(L"Cece") == std::wstring::npos && t2.find(L"cece") == std::wstring::npos) t2 = L"Cece · " + t2;
                SetWindowTextW(ventana, t2.c_str());
                return S_OK;
            },
            [&](ICoreWebView2DocumentTitleChangedEventHandler * h) { return web->add_DocumentTitleChanged(h, &t); });
        ajustar();
        ctrl->put_IsVisible(TRUE);
        if (listo) ir_al_panel();
        else if (fallo) ensenar_error();
        else ensenar_arranque();
    }
    void sin_navegador_integrado() {
        if (sin_webview) return;
        sin_webview = true;
        // Sin WebView2 Runtime (Windows 10 muy antiguo): el panel en el navegador; la app sigue en la bandeja.
        if (entorno(L"CECE_APP_PRUEBA").empty()) {  // (en las pruebas, sin ventanas que esperen un clic)
            MessageBoxW(ventana,
                        L"«Microsoft Edge WebView2 Runtime» is missing (it comes with Windows 11 and with Edge).\n\n"
                        L"I'm opening the panel in your browser; Cece stays in the tray (next to the clock).\n"
                        L"To have it in its window: winget install Microsoft.EdgeWebView2Runtime",
                        L"Cece", MB_ICONINFORMATION);
        }
        ShowWindow(ventana, SW_HIDE);
        if (listo && entorno(L"CECE_APP_PRUEBA").empty()) abrir_externo(url());
    }
    void ajustar() {
        if (!ctrl) return;
        RECT r;
        GetClientRect(ventana, &r);
        ctrl->put_Bounds(r);
    }

    // --- bandeja
    void poner_bandeja() {
        bandeja.cbSize = sizeof bandeja;
        bandeja.hWnd = ventana;
        bandeja.uID = 1;
        bandeja.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        bandeja.uCallbackMessage = WM_BANDEJA;
        bandeja.hIcon = icono_peq ? icono_peq : icono;
        wcscpy_s(bandeja.szTip, L"Cece · IA local");
        Shell_NotifyIconW(NIM_ADD, &bandeja);
    }
    void menu_bandeja() {
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING, ID_MOSTRAR, L"Abrir Cece");
        AppendMenuW(m, MF_STRING | (listo ? 0 : MF_GRAYED), ID_NAVEGADOR, L"Open the panel in the browser");
        AppendMenuW(m, MF_STRING, ID_MODELOS, L"Models folder");
        AppendMenuW(m, MF_STRING, ID_REGISTRO, L"Engine log");
        AppendMenuW(m, MF_STRING | (motor.propio || fallo ? 0 : MF_GRAYED), ID_REINICIAR, L"Restart the engine");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, ID_SALIR, L"Quit (stops the engine)");
        SetMenuDefaultItem(m, ID_MOSTRAR, FALSE);
        POINT p;
        GetCursorPos(&p);
        SetForegroundWindow(ventana);
        TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, p.x, p.y, 0, ventana, nullptr);
        DestroyMenu(m);
    }
    void mostrar() {
        if (sin_webview) { if (listo) abrir_externo(url()); return; }
        ShowWindow(ventana, IsIconic(ventana) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(ventana);
    }

    // --- tamaño y posición de la ventana (se recuerdan)
    std::wstring archivo_ventana() const { return carpeta_datos() + L"\\app\\ventana.txt"; }
    void guardar_ventana() {
        WINDOWPLACEMENT wp{sizeof wp};
        if (!GetWindowPlacement(ventana, &wp)) return;
        const RECT & r = wp.rcNormalPosition;
        char b[128];
        std::snprintf(b, sizeof b, "%ld %ld %ld %ld %d\n", r.left, r.top, r.right - r.left, r.bottom - r.top, wp.showCmd == SW_SHOWMAXIMIZED ? 1 : 0);
        crear_carpeta(carpeta_datos() + L"\\app");
        HANDLE f = CreateFileW(archivo_ventana().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return;
        DWORD e = 0;
        WriteFile(f, b, (DWORD) std::strlen(b), &e, nullptr);
        CloseHandle(f);
    }
    bool leer_ventana(RECT & r, bool & max) {
        const std::string t = leer_cola(archivo_ventana(), 256);
        long x = 0, y = 0, w = 0, h = 0;
        int m = 0;
        if (std::sscanf(t.c_str(), "%ld %ld %ld %ld %d", &x, &y, &w, &h, &m) != 5 || w < 400 || h < 300) return false;
        r = {x, y, x + w, y + h};
        max = m == 1;
        return MonitorFromRect(&r, MONITOR_DEFAULTTONULL) != nullptr;  // (el monitor de entonces ya no está: centrada)
    }

    // --- ventana
    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        App * a = reinterpret_cast<App *>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (m == WM_NCCREATE) {
            a = static_cast<App *>(reinterpret_cast<CREATESTRUCTW *>(l)->lpCreateParams);
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR) a);
            a->ventana = h;
        }
        return a ? a->manejar(m, w, l) : DefWindowProcW(h, m, w, l);
    }
    LRESULT manejar(UINT m, WPARAM w, LPARAM l) {
        switch (m) {
            case WM_SIZE: ajustar(); return 0;
            case WM_MOVE: if (ctrl) ctrl->NotifyParentWindowPositionChanged(); return 0;
            case WM_GETMINMAXINFO: {
                auto * mm = reinterpret_cast<MINMAXINFO *>(l);
                mm->ptMinTrackSize = {520, 420};
                return 0;
            }
            case WM_MOTOR:
                if (w == 1) {
                    listo = true;
                    if (l == 1) return 0;  // (abierto otra vez en el mismo sitio: el panel sigue donde estaba)
                    ir_al_panel();
                    if (sin_webview && entorno(L"CECE_APP_PRUEBA").empty()) abrir_externo(url());
                } else {
                    fallo = true;
                    ensenar_error();
                }
                return 0;
            case WM_BANDEJA:
                if (LOWORD(l) == WM_LBUTTONDBLCLK || LOWORD(l) == WM_LBUTTONUP) mostrar();
                else if (LOWORD(l) == WM_RBUTTONUP || LOWORD(l) == WM_CONTEXTMENU) menu_bandeja();
                return 0;
            case WM_COMMAND:
                switch (LOWORD(w)) {
                    case ID_MOSTRAR: mostrar(); break;
                    case ID_NAVEGADOR: abrir_externo(url()); break;
                    case ID_MODELOS: crear_carpeta(carpeta_datos() + L"\\Modelos"); abrir_externo(carpeta_datos() + L"\\Modelos"); break;
                    case ID_REGISTRO: if (!motor.registro.empty()) abrir_externo(motor.registro); break;
                    case ID_REINICIAR: reiniciar_motor(); break;
                    case ID_SALIR: PostMessageW(ventana, WM_CLOSE, 0, 0); break;
                }
                return 0;
            case WM_TIMER:
                // ¿Se cerró el motor mientras tanto (falta de memoria, por ejemplo)?
                if (listo && motor.propio && !motor.vivo()) {
                    listo = false;
                    const bool otra = motor.codigo_salida() != 0 && reabrir.toca();
                    motor.anotar_cierre(otra);
                    if (otra) { reabrir_motor(); return 0; }
                    fallo = true;
                    motor.error = "the engine closed";
                    ensenar_error();
                    if (IsIconic(ventana) || !IsWindowVisible(ventana)) mostrar();
                }
                return 0;
            case WM_CLOSE:
                guardar_ventana();
                KillTimer(ventana, 1);
                if (ctrl) { ctrl->Close(); ctrl->Release(); ctrl = nullptr; }
                if (web) { web->Release(); web = nullptr; }
                DestroyWindow(ventana);
                return 0;
            case WM_DESTROY:
                Shell_NotifyIconW(NIM_DELETE, &bandeja);
                PostQuitMessage(0);
                return 0;
        }
        return DefWindowProcW(ventana, m, w, l);
    }

    int correr(int mostrar_como) {
        WNDCLASSEXW c{sizeof c};
        c.lpfnWndProc = proc;
        c.hInstance = inst;
        c.hIcon = icono;
        c.hIconSm = icono_peq;
        c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        c.hbrBackground = CreateSolidBrush(RGB(15, 17, 23));
        c.lpszClassName = kClase;
        RegisterClassExW(&c);
        RECT r{};
        bool max = false;
        int x = CW_USEDEFAULT, y = CW_USEDEFAULT, an = 1280, al = 860;
        if (leer_ventana(r, max)) { x = r.left; y = r.top; an = r.right - r.left; al = r.bottom - r.top; }
        else {  // centrada, a la medida de la pantalla
            RECT t{};
            SystemParametersInfoW(SPI_GETWORKAREA, 0, &t, 0);
            an = std::min<int>(an, (t.right - t.left) * 9 / 10);
            al = std::min<int>(al, (t.bottom - t.top) * 9 / 10);
            x = t.left + ((t.right - t.left) - an) / 2;
            y = t.top + ((t.bottom - t.top) - al) / 2;
        }
        ventana = CreateWindowExW(0, kClase, L"Cece", WS_OVERLAPPEDWINDOW, x, y, an, al, nullptr, nullptr, inst, this);
        if (!ventana) return 1;
        const BOOL oscuro = TRUE;  // barra de título oscura, como el panel
        DwmSetWindowAttribute(ventana, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &oscuro, sizeof oscuro);
        ShowWindow(ventana, max ? SW_SHOWMAXIMIZED : mostrar_como);
        UpdateWindow(ventana);
        poner_bandeja();
        SetTimer(ventana, 1, 3000, nullptr);
        arrancar_motor();
        crear_webview();
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        // Salir: primero la vista, luego el motor (de forma ordenada).
        cancelar = true;
        if (ctrl) { ctrl->Close(); ctrl->Release(); ctrl = nullptr; }
        if (web) { web->Release(); web = nullptr; }
        if (entorno_wv) { entorno_wv->Release(); entorno_wv = nullptr; }
        if (hilo.joinable()) hilo.join();
        motor.parar();
        if (motor.job) CloseHandle(motor.job);
        return 0;
    }
};

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int mostrar_como) {
    // Una sola: si ya está abierta, se trae delante.
    HANDLE unica = CreateMutexW(nullptr, TRUE, L"Local\\CeceLocalAiApp");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND otra = FindWindowW(kClase, nullptr);
        if (otra) {
            ShowWindow(otra, IsIconic(otra) ? SW_RESTORE : SW_SHOW);
            SetForegroundWindow(otra);
        }
        return 0;
    }
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    App app;
    app.inst = inst;
    app.icono = (HICON) LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    app.icono_peq = (HICON) LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    int argc = 0;
    if (LPWSTR * argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        for (int i = 1; i + 1 < argc; ++i)
            if (std::wstring(argv[i]) == L"--puerto") app.puerto_pedido = _wtoi(argv[i + 1]);
        LocalFree(argv);
    }
    const int r = app.correr(mostrar_como);
    CoUninitialize();
    WSACleanup();
    if (unica) CloseHandle(unica);
    return r;
}
