// optimizar.hpp - 🧹 deja más RAM y más gráfica libres para el modelo al arrancar.
//
// Windows, sin administrador y sin tocar ajustes del sistema (nada que haya que deshacer luego):
//   - Los programas abiertos que no estás usando sueltan la RAM que no necesitan (EmptyWorkingSet).  No se cierran ni
//     pierden nada: si vuelves a ellos, Windows les devuelve sus páginas.
//   - Cece y sus motores salen del modo ahorro (EcoQoS) en el que Windows 11 mete a los programas sin ventana.
//   - Los programas que TÚ pongas en «cece settings close» se cierran como con la X (preguntan si hay algo sin guardar).
//     Nunca se mata un programa a la fuerza.
// Linux y macOS ya reparten así la RAM ellos solos, y no dejan que un programa toque la de otro: ahí no hay nada que hacer.
#pragma once

#include "util.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <thread>

#if defined(_WIN32)
#include <psapi.h>
#include <tlhelp32.h>
#include <pdh.h>
#endif

namespace cece::optimizar {

struct Informe {
    bool vale = false;             // (solo Windows)
    int recortados = 0;            // programas que soltaron RAM
    uint64_t antes = 0, despues = 0;  // RAM libre
    std::vector<std::string> cerrados, siguen;  // los de «cerrar»: los que se cerraron y los que no
    std::vector<std::pair<std::string, uint64_t>> vram;  // quién usa la gráfica (de más a menos)
};

// "Discord.exe, chrome" → {"discord", "chrome"}
inline std::set<std::string> nombres(const std::string & lista) {
    std::set<std::string> r;
    for (std::string x : partir(lista, ',')) {
        x = minus(recortar(x));
        if (x.size() > 4 && x.compare(x.size() - 4, 4, ".exe") == 0) x.resize(x.size() - 4);
        if (!x.empty()) r.insert(x);
    }
    return r;
}

// Los que no se tocan nunca, aunque estén en la lista: sin ellos Windows (o el propio Cece) deja de ir.
inline bool protegido(const std::string & n) {
    static const std::set<std::string> s = {"", "system", "registry", "idle", "smss", "csrss", "wininit", "winlogon", "services", "lsass",
        "svchost", "dwm", "explorer", "fontdrvhost", "sihost", "ctfmon", "audiodg", "conhost", "memory compression", "secure system",
        "msmpeng", "nissrv", "securityhealthservice", "securityhealthsystray", "windowsterminal", "openconsole", "cmd", "powershell", "pwsh"};
    return s.count(n) > 0 || n.rfind("cece", 0) == 0;
}

#if defined(_WIN32)
// 🏎️ Fuera del modo ahorro y con algo más de prioridad que los programas de fondo.
inline void rendimiento(HANDLE p) {
    if (GetPriorityClass(p) == NORMAL_PRIORITY_CLASS) SetPriorityClass(p, ABOVE_NORMAL_PRIORITY_CLASS);
    // (ProcessPowerThrottling = 4; se busca al vuelo: no está en Windows viejos)
    struct { ULONG version, control, estado; } t{1, 1, 0};
    using F = BOOL(WINAPI *)(HANDLE, int, LPVOID, DWORD);
    if (HMODULE k = GetModuleHandleW(L"kernel32.dll"))
        if (auto f = reinterpret_cast<F>(reinterpret_cast<void *>(GetProcAddress(k, "SetProcessInformation")))) f(p, 4, &t, sizeof t);
}

struct Proceso {
    DWORD pid = 0;
    std::string nombre;
};

inline std::vector<Proceso> procesos() {
    std::vector<Proceso> v;
    DWORD mia = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &mia);
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (s == INVALID_HANDLE_VALUE) return v;
    PROCESSENTRY32W e{};
    e.dwSize = sizeof e;
    for (BOOL hay = Process32FirstW(s, &e); hay; hay = Process32NextW(s, &e)) {
        DWORD ses = 0;
        if (!ProcessIdToSessionId(e.th32ProcessID, &ses) || ses != mia) continue;  // (solo los de tu sesión)
        std::string n = minus(utf8_de(e.szExeFile));
        if (n.size() > 4 && n.compare(n.size() - 4, 4, ".exe") == 0) n.resize(n.size() - 4);
        v.push_back({e.th32ProcessID, n});
    }
    CloseHandle(s);
    return v;
}

inline uint64_t cpu_de(HANDLE p) {
    FILETIME a, b, k, u;
    if (!GetProcessTimes(p, &a, &b, &k, &u)) return 0;
    auto n = [](const FILETIME & f) { return ((uint64_t) f.dwHighDateTime << 32) | f.dwLowDateTime; };
    return n(k) + n(u);
}

// Quién usa la memoria de la gráfica (los contadores de Windows: valen para cualquier marca).
inline std::vector<std::pair<std::string, uint64_t>> uso_vram() {
    std::map<std::string, uint64_t> suma;
    std::map<DWORD, std::string> quien;
    for (const auto & p : procesos()) quien[p.pid] = p.nombre;
    PDH_HQUERY q = nullptr;
    PDH_HCOUNTER c = nullptr;
    if (PdhOpenQueryW(nullptr, 0, &q) != ERROR_SUCCESS) return {};
    if (PdhAddEnglishCounterW(q, L"\\GPU Process Memory(*)\\Dedicated Usage", 0, &c) == ERROR_SUCCESS && PdhCollectQueryData(q) == ERROR_SUCCESS) {
        DWORD bytes = 0, n = 0;
        PdhGetFormattedCounterArrayW(c, PDH_FMT_LARGE, &bytes, &n, nullptr);
        if (bytes > 0) {
            std::vector<uint64_t> mem(bytes / 8 + 1);  // (alineado)
            auto * v = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W *>(mem.data());
            if (PdhGetFormattedCounterArrayW(c, PDH_FMT_LARGE, &bytes, &n, v) == ERROR_SUCCESS)
                for (DWORD i = 0; i < n; ++i) {
                    unsigned long pid = 0;
                    if (!v[i].szName || std::swscanf(v[i].szName, L"pid_%lu", &pid) != 1 || v[i].FmtValue.largeValue <= 0) continue;
                    const auto it = quien.find(pid);
                    if (it != quien.end() && it->second.rfind("cece", 0) != 0) suma[it->second] += (uint64_t) v[i].FmtValue.largeValue;
                }
        }
    }
    PdhCloseQuery(q);
    std::vector<std::pair<std::string, uint64_t>> r(suma.begin(), suma.end());
    std::sort(r.begin(), r.end(), [](const auto & a, const auto & b) { return a.second > b.second; });
    while (!r.empty() && (r.size() > 5 || r.back().second < 50ull * 1024 * 1024)) r.pop_back();
    return r;
}

inline BOOL CALLBACK cerrar_ventana(HWND h, LPARAM l) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (reinterpret_cast<const std::set<DWORD> *>(l)->count(pid) && IsWindowVisible(h) && !GetWindow(h, GW_OWNER)) PostMessageW(h, WM_CLOSE, 0, 0);
    return TRUE;
}

inline uint64_t ram_disponible() {
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof m;
    return GlobalMemoryStatusEx(&m) ? m.ullAvailPhys : 0;
}

inline Informe hacer(const std::string & cerrar, bool con_vram) {
    Informe r;
    r.vale = true;
    rendimiento(GetCurrentProcess());
    r.antes = ram_disponible();

    // Los que pediste cerrar, como con la X; hasta 5 s para que terminen.
    const std::set<std::string> lista = nombres(cerrar);
    if (!lista.empty()) {
        std::set<DWORD> pids;
        std::set<std::string> vistos;
        for (const auto & p : procesos())
            if (lista.count(p.nombre) && !protegido(p.nombre)) { pids.insert(p.pid); vistos.insert(p.nombre); }
        if (!pids.empty()) {
            EnumWindows(cerrar_ventana, reinterpret_cast<LPARAM>(&pids));
            std::set<std::string> quedan = vistos;
            for (int i = 0; i < 20 && !quedan.empty(); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                quedan.clear();
                for (const auto & p : procesos()) if (vistos.count(p.nombre)) quedan.insert(p.nombre);
            }
            for (const auto & n : vistos) (quedan.count(n) ? r.siguen : r.cerrados).push_back(n);
        }
    }

    // Los que no usas: ni el de la ventana de delante, ni los que están trabajando (más del 1 % de un núcleo).
    DWORD delante = 0;
    if (HWND h = GetForegroundWindow()) GetWindowThreadProcessId(h, &delante);
    struct Cand { HANDLE h; uint64_t cpu; };
    std::vector<Cand> cs;
    std::string n_delante;
    const auto ps = procesos();
    for (const auto & p : ps) if (p.pid == delante) n_delante = p.nombre;
    for (const auto & p : ps) {
        if (p.pid == GetCurrentProcessId() || p.nombre == n_delante || protegido(p.nombre)) continue;
        HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_SET_QUOTA | PROCESS_VM_READ, FALSE, p.pid);
        if (!h) continue;  // (de otro usuario o de administrador: no se toca)
        PROCESS_MEMORY_COUNTERS m{};
        if (GetProcessMemoryInfo(h, &m, sizeof m) && m.WorkingSetSize > 50u * 1024 * 1024) cs.push_back({h, cpu_de(h)});
        else CloseHandle(h);
    }
    if (!cs.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(300));
    for (auto & c : cs) {
        if (cpu_de(c.h) - c.cpu < 30000 && EmptyWorkingSet(c.h)) ++r.recortados;  // (3 ms de CPU en 300 ms; unidades de 100 ns)
        CloseHandle(c.h);
    }
    if (r.recortados) std::this_thread::sleep_for(std::chrono::milliseconds(200));
    r.despues = ram_disponible();
    if (con_vram) r.vram = uso_vram();
    return r;
}
#else
inline Informe hacer(const std::string &, bool) { return {}; }
#endif

// 💤 Que el PC no se duerma a mitad de una respuesta o de una tarea larga (la pantalla sí se puede apagar).
inline void despierto() {
#if defined(_WIN32)
    SetThreadExecutionState(ES_SYSTEM_REQUIRED);  // (solo pone a cero el contador: no hay nada que deshacer)
#endif
}

// Lo mismo mientras viva: para una descarga, que puede durar horas.  (Con la batería, Windows puede dormirse igual.)
struct Despierto {
#if defined(_WIN32)
    Despierto() { SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED); }
    ~Despierto() { SetThreadExecutionState(ES_CONTINUOUS); }
#else
    Despierto() {}
    ~Despierto() {}
#endif
    Despierto(const Despierto &) = delete;
    Despierto & operator=(const Despierto &) = delete;
};

inline std::string unir(const std::vector<std::string> & v) {
    std::string r;
    for (const auto & x : v) r += (r.empty() ? "" : ", ") + x;
    return r;
}

// Una línea al arrancar (nada si no hubo nada que hacer); con `todo`, el informe entero («cece optimize»).
inline void contar(const Informe & r, bool todo) {
    if (!r.vale) {
        if (todo) std::printf("🧹 Nothing to do here: this system already gives the RAM of idle programs to the one that needs it.\n");
        return;
    }
    const uint64_t mas = r.despues > r.antes ? r.despues - r.antes : 0;
    if (mas > 50ull * 1024 * 1024 || todo)
        std::printf("%s🧹 PC optimized:%s %s more RAM free (%s now) · %d idle programs trimmed\n", VERDE, RESET, gb(mas).c_str(),
                    gb(r.despues).c_str(), r.recortados);
    if (!r.cerrados.empty()) std::printf("   ✓ Closed: %s\n", unir(r.cerrados).c_str());
    if (!r.siguen.empty()) std::printf("%s   ⚠ Still open (something unsaved, or it hides in the tray): %s%s\n", AMARILLO, unir(r.siguen).c_str(), RESET);
    if (!todo) return;
    if (r.vram.empty()) std::printf("   🎮 No other program uses much of the graphics card.\n");
    else {
        std::printf("   🎮 Using the graphics card:");
        for (const auto & [n, b] : r.vram) std::printf(" %s (%s)", n.c_str(), gb(b).c_str());
        std::printf("\n      To close some each time Cece starts: cece settings close %s\n", r.vram[0].first.c_str());
    }
}

}  // namespace cece::optimizar
