// discos.hpp - 💽 Los discos del equipo y desde cuál corre la IA.
//
// Magnitude lee del disco los expertos (y la tabla Engram) mientras escribe, y los demás motores leen de él lo que no cabe en la
// memoria: el disco que cuenta es el del archivo del modelo.  Elegir el disco es elegir dónde viven los modelos: los nuevos se
// instalan ahí y los que ya hay se pueden mover.  Los que se quedan en otro disco siguen funcionando.
#pragma once

#include "util.hpp"

#include <functional>
#include <map>
#include <set>

#if defined(_WIN32)
#include <winioctl.h>
#elif defined(__APPLE__)
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/stat.h>
#else
#include <sys/stat.h>
#include <sys/sysmacros.h>
#endif

namespace cece {

struct Disco {
    std::string id;         // con lo que se elige: «D:», «/mnt/datos»
    std::string nombre;     // su etiqueta («Datos»)
    std::string tipo;       // «NVMe SSD», «SSD», «hard disk», «USB SSD», «USB disk», «network»; vacío: no se sabe
    fs::path raiz;
    uint64_t total = 0, libre = 0;
    bool de_cece = false;   // donde está la carpeta de datos de Cece
    bool lento = false;     // para leer expertos mientras escribe
    bool archivos_4gb = false;  // FAT32: ningún archivo de más de 4 GB
    bool solo_lectura = false;
};

// ¿Son la misma ruta?  (Aunque una pase por un enlace o, en Windows y macOS, cambien las mayúsculas.)
inline bool misma_ruta(const fs::path & a, const fs::path & b) {
    std::error_code e1, e2;
    if (fs::equivalent(a, b, e1) && !e1) return true;
    if (a.empty() || b.empty()) return false;
    const fs::path x = fs::weakly_canonical(a, e1), y = fs::weakly_canonical(b, e2);
    if (e1 || e2) return a == b;
#if defined(_WIN32) || defined(__APPLE__)
    return minus(ruta_txt(x)) == minus(ruta_txt(y));
#else
    return x == y;
#endif
}

// En qué disco (volumen) está una ruta, exista o no todavía.
inline std::string volumen_de(const fs::path & p) {
    std::error_code ec;
    fs::path q = fs::absolute(p, ec);
    while (!q.empty() && !fs::exists(q, ec) && q.has_parent_path() && q.parent_path() != q) q = q.parent_path();
#if defined(_WIN32)
    wchar_t v[MAX_PATH] = {0};
    if (GetVolumePathNameW(q.wstring().c_str(), v, MAX_PATH)) return minus(utf8_de(std::wstring(v)));
    return minus(ruta_txt(q.root_path()));
#else
    struct stat s{};
    if (stat(q.c_str(), &s) != 0) return "";
    return std::to_string((unsigned long long) s.st_dev);
#endif
}

namespace detalle_discos {

#if defined(_WIN32)
// El sitio libre y el total.  Una unidad de red apagada puede tardar medio minuto en contestar: si no contesta en 2 s, no está.
inline bool espacio_windows(const std::wstring & raiz, bool red, uint64_t & libre, uint64_t & total) {
    const auto mirar = [](const std::wstring & r, uint64_t & l, uint64_t & t) {
        ULARGE_INTEGER a{}, b{};
        if (!GetDiskFreeSpaceExW(r.c_str(), &a, &b, nullptr)) return false;
        l = a.QuadPart;
        t = b.QuadPart;
        return true;
    };
    if (!red) return mirar(raiz, libre, total);
    static std::mutex mu;
    static std::set<std::wstring> apagadas;
    std::lock_guard<std::mutex> l(mu);
    if (apagadas.count(raiz)) return false;
    struct Dato { std::atomic<int> estado{0}; uint64_t libre = 0, total = 0; };
    auto d = std::make_shared<Dato>();
    std::thread([d, raiz, mirar] { const bool ok = mirar(raiz, d->libre, d->total); d->estado = ok ? 1 : 2; }).detach();
    for (int i = 0; i < 40 && d->estado == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if (d->estado == 0) apagadas.insert(raiz);
    if (d->estado != 1) return false;
    libre = d->libre;
    total = d->total;
    return true;
}
// El tipo, sin permisos de administrador: por qué bus va y si tarda en moverse de un sitio a otro (los de platos).
inline std::string tipo_windows(wchar_t letra) {
    const std::wstring dev = std::wstring(L"\\\\.\\") + letra + L":";
    HANDLE h = CreateFileW(dev.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return "";
    STORAGE_PROPERTY_QUERY q{};
    q.PropertyId = StorageDeviceProperty;
    q.QueryType = PropertyStandardQuery;
    alignas(8) char b[2048] = {0};
    DWORD n = 0;
    int bus = -1;
    if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof q, b, sizeof b, &n, nullptr) && n >= sizeof(STORAGE_DEVICE_DESCRIPTOR))
        bus = (int) reinterpret_cast<STORAGE_DEVICE_DESCRIPTOR *>(b)->BusType;
    q.PropertyId = StorageDeviceSeekPenaltyProperty;
    DEVICE_SEEK_PENALTY_DESCRIPTOR p{};
    int platos = -1;
    if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof q, &p, sizeof p, &n, nullptr) && n >= sizeof p) platos = p.IncursSeekPenalty ? 1 : 0;
    CloseHandle(h);
    if (bus == 17) return "NVMe SSD";                                   // BusTypeNvme
    if (bus == 7) return platos == 0 ? "USB SSD" : "USB disk";          // BusTypeUsb
    if (platos == 1) return "hard disk";
    return platos == 0 || bus == 11 ? "SSD" : "";
}
#elif !defined(__APPLE__)
inline std::string linea_de(const fs::path & p) {
    std::ifstream f(p);
    std::string l;
    std::getline(f, l);
    return recortar(l);
}
// El tipo, por /sys: el disco de la partición (o los de debajo, si es LVM, LUKS o RAID).
inline std::string tipo_linux(const fs::path & sys, int vueltas = 0) {
    std::error_code ec;
    const fs::path real = fs::canonical(sys, ec);
    if (ec || vueltas > 4) return "";
    if (fs::is_directory(real / "slaves", ec)) {
        std::string peor;
        for (const auto & x : fs::directory_iterator(real / "slaves", ec)) {
            const std::string t = tipo_linux(x.path(), vueltas + 1);
            if (peor.empty() || contiene(t, "disk")) peor = t;
        }
        if (!peor.empty()) return peor;
    }
    fs::path disco = real;
    if (!fs::exists(disco / "queue", ec)) disco = real.parent_path();
    const std::string r = linea_de(disco / "queue" / "rotational"), donde = ruta_txt(real);
    if (contiene(donde, "/virtio") || contiene(minus(donde), "/vmbus") || contiene(donde, "/xen")) return "";  // (una máquina virtual o WSL: no lo saben decir)
    if (contiene(donde, "/nvme")) return "NVMe SSD";
    if (contiene(donde, "/usb")) return r == "0" ? "USB SSD" : "USB disk";
    return r == "1" ? "hard disk" : r == "0" ? "SSD" : "";
}
// «/mnt/mis\040datos» → «/mnt/mis datos»
inline std::string sin_octales(const std::string & s) {
    std::string r;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 3 < s.size() && s[i + 1] >= '0' && s[i + 1] <= '3') {
            r += (char) std::strtol(s.substr(i + 1, 3).c_str(), nullptr, 8);
            i += 3;
        } else r += s[i];
    }
    return r;
}
#endif

}  // namespace detalle_discos

// Los discos donde se pueden guardar modelos (de 4 GB o más), primero el de Cece.
// `con_tipo`: también si es un SSD o de platos (en macOS hay que preguntárselo a otro programa).
inline std::vector<Disco> listar_discos(bool con_tipo = true) {
    std::vector<Disco> v;
    std::error_code ec;
    const std::string mio = volumen_de(carpeta_datos());
    if (const std::string falsos = entorno("CECE_PRUEBA_DISCOS"); !falsos.empty()) {  // (solo pruebas: «carpeta|nombre|tipo;…»)
        for (const std::string & x : partir(falsos, ';')) {
            const auto c = partir(x, '|');
            if (c.size() < 3) continue;
            Disco d;
            d.id = c[0];
            d.raiz = ruta(c[0]);
            d.nombre = c[1];
            d.tipo = c[2];
            const auto s = fs::space(d.raiz, ec);
            if (ec) continue;
            d.total = s.capacity;
            d.libre = s.available;
            d.de_cece = empieza(ruta_txt(carpeta_datos()), c[0]);
            v.push_back(d);
        }
    }
#if defined(_WIN32)
    else {
        const UINT antes = SetErrorMode(SEM_FAILCRITICALERRORS);  // (un lector de tarjetas vacío no abre una ventana)
        const DWORD letras = GetLogicalDrives();
        for (int i = 0; i < 26; ++i) {
            if (!(letras & (1u << i))) continue;
            const wchar_t letra = (wchar_t) (L'A' + i);
            const std::wstring raiz = std::wstring(1, letra) + L":\\";
            const UINT t = GetDriveTypeW(raiz.c_str());
            if (t != DRIVE_FIXED && t != DRIVE_REMOVABLE && t != DRIVE_REMOTE) continue;
            uint64_t libre = 0, total = 0;
            if (!detalle_discos::espacio_windows(raiz, t == DRIVE_REMOTE, libre, total)) continue;
            Disco d;
            d.id = std::string(1, (char) letra) + ":";
            d.raiz = fs::path(raiz);
            d.total = total;
            d.libre = libre;
            wchar_t etiqueta[MAX_PATH + 1] = {0}, sistema[MAX_PATH + 1] = {0};
            DWORD marcas = 0;
            if (GetVolumeInformationW(raiz.c_str(), etiqueta, MAX_PATH, nullptr, nullptr, &marcas, sistema, MAX_PATH)) {
                d.nombre = utf8_de(std::wstring(etiqueta));
                d.solo_lectura = (marcas & FILE_READ_ONLY_VOLUME) != 0;
                d.archivos_4gb = std::wstring(sistema) == L"FAT32" || std::wstring(sistema) == L"FAT";
            }
            d.tipo = t == DRIVE_REMOTE ? "network" : con_tipo ? detalle_discos::tipo_windows(letra) : "";
            d.de_cece = volumen_de(d.raiz) == mio;
            v.push_back(d);
        }
        SetErrorMode(antes);
    }
#elif defined(__APPLE__)
    else {
        struct statfs * m = nullptr;
        const int n = getmntinfo(&m, MNT_NOWAIT);
        for (int i = 0; i < n; ++i) {
            const std::string donde = m[i].f_mntonname;
            if (donde != "/" && !empieza(donde, "/Volumes/")) continue;
            if ((m[i].f_flags & MNT_RDONLY) && donde != "/") continue;  // (las imágenes .dmg)
            Disco d;
            d.id = donde;
            d.raiz = donde == "/" ? carpeta_datos().root_path() : fs::path(donde);
            d.nombre = donde == "/" ? "Macintosh HD" : donde.substr(9);
            const auto s = fs::space(donde == "/" ? carpeta_datos().parent_path() : fs::path(donde), ec);
            if (ec) continue;
            d.total = s.capacity;
            d.libre = s.available;
            d.archivos_4gb = std::string(m[i].f_fstypename) == "msdos";
            if (!(m[i].f_flags & MNT_LOCAL)) d.tipo = "network";
            else if (FILE * f = !con_tipo ? nullptr : popen(("diskutil info '" + std::string(m[i].f_mntfromname) + "' 2>/dev/null").c_str(), "r")) {
                std::string t;
                char b[1024];
                while (std::fgets(b, sizeof b, f)) t += b;
                pclose(f);
                const auto campo = [&](const char * k) {
                    const size_t p = t.find(k);
                    if (p == std::string::npos) return std::string();
                    const size_t a = t.find(':', p) + 1;
                    return recortar(t.substr(a, t.find('\n', a) - a));
                };
                const std::string bus = campo("Protocol"), ssd = campo("Solid State");
                d.tipo = bus == "USB" ? (ssd == "Yes" ? "USB SSD" : "USB disk") : ssd == "No" ? "hard disk" : contiene(bus, "Fabric") || contiene(bus, "PCI") ? "NVMe SSD" : ssd == "Yes" ? "SSD" : "";
            }
            d.de_cece = donde == "/" ? !empieza(ruta_txt(carpeta_datos()), "/Volumes/") : empieza(ruta_txt(carpeta_datos()), donde + "/");
            v.push_back(d);
        }
    }
#else
    else {
        static const std::set<std::string> kSistemas = {"ext2", "ext3", "ext4", "xfs", "btrfs", "f2fs", "zfs", "bcachefs", "ntfs", "ntfs3", "fuseblk",
                                                        "exfat", "vfat", "jfs", "reiserfs", "nfs", "nfs4", "cifs", "smb3", "9p", "drvfs", "virtiofs", "overlay"};
        std::ifstream f("/proc/self/mountinfo");
        std::map<std::string, size_t> vistos;  // el disco → cuál es en `v`
        for (std::string l; std::getline(f, l);) {
            const size_t sep = l.find(" - ");
            if (sep == std::string::npos) continue;
            const auto a = partir(l.substr(0, sep), ' '), b = partir(l.substr(sep + 3), ' ');
            if (a.size() < 6 || b.size() < 2 || !kSistemas.count(b[0])) continue;
            const std::string donde = detalle_discos::sin_octales(a[4]), fuente = detalle_discos::sin_octales(b[1]);
            if (b[0] == "overlay" && donde != "/") continue;
            bool fuera = false;
            for (const char * p : {"/boot", "/efi", "/snap", "/proc", "/sys", "/dev", "/run/", "/etc", "/var/lib/docker", "/var/lib/containers", "/usr", "/nix/store"})
                fuera |= empieza(donde, p) && !empieza(donde, "/run/media/");
            if (fuera || !fs::is_directory(ruta(donde), ec)) continue;
            Disco d;
            d.id = donde;
            d.raiz = ruta(donde);
            const auto s = fs::space(d.raiz, ec);
            if (ec) continue;
            d.total = s.capacity;
            d.libre = s.available;
            d.solo_lectura = a[5].rfind("ro", 0) == 0;
            d.archivos_4gb = b[0] == "vfat";
            struct stat st{};
            const bool bloque = empieza(fuente, "/dev/") && stat(fuente.c_str(), &st) == 0 && S_ISBLK(st.st_mode);
            d.de_cece = volumen_de(d.raiz) == mio;
            // (el mismo disco montado en varios sitios, como / y /home en btrfs: solo uno, y mejor aquel donde está Cece)
            if (const auto ya = vistos.insert({bloque ? fuente : a[2], v.size()}); !ya.second) {
                Disco & x = v[ya.first->second];
                if (d.de_cece && !x.de_cece) { x.id = d.id; x.raiz = d.raiz; x.de_cece = true; }
                continue;
            }
            if (b[0] == "nfs" || b[0] == "nfs4" || b[0] == "cifs" || b[0] == "smb3") d.tipo = "network";
            else if (b[0] == "9p" || b[0] == "drvfs" || b[0] == "virtiofs") d.tipo = "Windows disk, through WSL";
            else if (bloque && con_tipo) {
                d.tipo = detalle_discos::tipo_linux(fs::path("/sys/dev/block") / (std::to_string(major(st.st_rdev)) + ":" + std::to_string(minor(st.st_rdev))));
                for (const auto & x : fs::directory_iterator("/dev/disk/by-label", ec)) {
                    std::error_code e2;
                    if (fs::equivalent(x.path(), ruta(fuente), e2)) d.nombre = ruta_txt(x.path().filename());
                }
            }
            v.push_back(d);
        }
    }
#endif
    std::vector<Disco> r;
    for (auto & d : v) {
        d.lento = d.tipo == "hard disk" || d.tipo == "USB disk" || d.tipo == "network" || contiene(d.tipo, "WSL");
        if (d.de_cece || (d.total >= 4000000000ull && !d.solo_lectura)) r.push_back(d);
    }
    std::stable_sort(r.begin(), r.end(), [](const Disco & a, const Disco & b) { return a.de_cece > b.de_cece; });
    return r;
}

// La carpeta de los modelos en ese disco: en el de Cece, la de siempre.
inline fs::path modelos_en(const Disco & d) { return d.de_cece ? carpeta_modelos_normal() : d.raiz / "cece-local-ai" / "Modelos"; }

// El disco donde está una ruta (o ninguno).
inline const Disco * disco_de(const std::vector<Disco> & v, const fs::path & p) {
    const Disco * r = nullptr;
    const std::string vol = volumen_de(p), t = ruta_txt(p);
    for (const Disco & d : v) {
        const std::string raiz = ruta_txt(d.raiz);
        const bool dentro = empieza(minus(t), minus(raiz));
        if (dentro && (!r || raiz.size() > ruta_txt(r->raiz).size()) && (vol.empty() || volumen_de(d.raiz) == vol || !entorno("CECE_PRUEBA_DISCOS").empty())) r = &d;
    }
    if (!r) for (const Disco & d : v) if (volumen_de(d.raiz) == vol && !vol.empty()) return &d;
    return r;
}

// Lo que escribe el usuario → la carpeta donde irán los modelos.  Vale la letra («D:», «d»), el número de la lista, la etiqueta,
// el tipo si solo hay uno («nvme»), una carpeta («D:\IA») o «auto» (la de siempre: ruta vacía).  false: no lo hay.
inline bool elegir_disco(const std::string & texto, const std::vector<Disco> & v, fs::path & carpeta, std::string & err) {
    const std::string t = recortar(texto), m = minus(t);
    carpeta.clear();
    if (m.empty() || m == "auto" || m == "default" || m == "normal" || m == "automatic") return true;
    const Disco * d = nullptr;
    const auto sin_barra = [](std::string s) { while (s.size() > 1 && (s.back() == '/' || s.back() == '\\')) s.pop_back(); return s; };
    if (std::all_of(m.begin(), m.end(), [](unsigned char c) { return std::isdigit(c); })) {
        const size_t i = (size_t) std::strtoull(m.c_str(), nullptr, 10);
        if (i >= 1 && i <= v.size()) d = &v[i - 1];
    }
    for (const Disco & x : v) {
        const std::string id = minus(x.id);
        if (!d && (sin_barra(m) == id || (id.size() == 2 && id[1] == ':' && m == id.substr(0, 1)))) d = &x;
    }
    if (!d) {
        std::vector<const Disco *> por_nombre;
        for (const Disco & x : v) if (minus(x.nombre) == m) por_nombre.push_back(&x);
        if (por_nombre.empty()) for (const Disco & x : v) if (!x.tipo.empty() && (minus(x.tipo) == m || empieza(minus(x.tipo), m + " "))) por_nombre.push_back(&x);
        if (por_nombre.size() == 1) d = por_nombre[0];
        else if (por_nombre.size() > 1) { err = "there's more than one «" + t + "»: write its letter or its number"; return false; }
    }
    if (d) {
        if (d->solo_lectura) { err = d->id + " is read-only"; return false; }
        carpeta = d->de_cece ? fs::path() : modelos_en(*d);
        return true;
    }
    // Una carpeta escrita entera.
    const fs::path p = ruta(t);
    std::error_code ec;
    if (p.is_absolute()) {
        fs::path raiz = p;
        while (!fs::exists(raiz, ec) && raiz.has_parent_path() && raiz.parent_path() != raiz) raiz = raiz.parent_path();
        if (!fs::exists(raiz, ec)) { err = "«" + t + "» isn't connected or doesn't exist"; return false; }
        if (fs::exists(p, ec) && !fs::is_directory(p, ec)) { err = "«" + t + "» is a file, not a folder"; return false; }
        carpeta = p.lexically_normal();
        return true;
    }
    err = "I can't find the disk «" + t + "»";
    return false;
}

// ¿Se puede escribir ahí?  Crea la carpeta y un archivo de un byte (y lo borra).
inline bool se_puede_escribir(const fs::path & carpeta, std::string & err) {
    std::error_code ec;
    fs::create_directories(carpeta, ec);
    const fs::path f = carpeta / ".cece-prueba";
    {
        std::ofstream o(f, std::ios::binary);
        o << 'x';
        if (!o) { err = "I can't write in " + ruta_txt(carpeta) + (ec ? ": " + ec.message() : std::string()); return false; }
    }
    fs::remove(f, ec);
    return true;
}

// ⏱ A cuánto lee el disco de verdad (GB/s): trozos de 1 MB repartidos por un archivo grande, sin la caché del sistema.  0: no se pudo.
inline double medir_lectura(const fs::path & archivo, double segundos = 1.5) {
    std::error_code ec;
    const uint64_t tam = fs::file_size(archivo, ec);
    if (ec || tam < 64ull << 20) return 0;
    const size_t trozo = 4u << 20, n_max = 4096;
    uint64_t leidos = 0, x = 88172645463325252ull;
    const uint64_t huecos = tam / trozo;
    auto t0 = std::chrono::steady_clock::now();
    const auto pasa = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
#if defined(_WIN32)
    HANDLE h = CreateFileW(archivo.wstring().c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, nullptr);
    if (h == INVALID_HANDLE_VALUE) return 0;
    void * b = VirtualAlloc(nullptr, trozo, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
#else
    int modo = O_RDONLY;
#if defined(O_DIRECT)
    modo |= O_DIRECT;
#endif
    int h = open(archivo.c_str(), modo);
    if (h < 0) h = open(archivo.c_str(), O_RDONLY);
    if (h < 0) return 0;
#if defined(__APPLE__)
    fcntl(h, F_NOCACHE, 1);
#endif
    void * b = nullptr;
    if (posix_memalign(&b, 4096, trozo) != 0) b = nullptr;
#endif
    for (size_t i = 0; b && i < n_max && (i < 2 || pasa() < segundos); ++i) {
        // (la primera lectura no cuenta: abrir el archivo así obliga a acabar de escribir lo que hubiera pendiente)
        if (i == 1) { t0 = std::chrono::steady_clock::now(); leidos = 0; }
        x ^= x << 13; x ^= x >> 7; x ^= x << 17;
        const uint64_t donde = (x % huecos) * trozo;
#if defined(_WIN32)
        LARGE_INTEGER p;
        p.QuadPart = (LONGLONG) donde;
        DWORD n = 0;
        if (!SetFilePointerEx(h, p, nullptr, FILE_BEGIN) || !ReadFile(h, b, (DWORD) trozo, &n, nullptr) || n == 0) break;
#else
        const ssize_t n = pread(h, b, trozo, (off_t) donde);
        if (n <= 0) break;
#endif
        leidos += (uint64_t) n;
    }
    const double s = pasa();
#if defined(_WIN32)
    if (b) VirtualFree(b, 0, MEM_RELEASE);
    CloseHandle(h);
#else
    std::free(b);
    close(h);
#endif
    return leidos > 0 && s > 0 ? (double) leidos / s / 1e9 : 0;
}

// Lo mismo, de un disco: con un modelo que haya en él o, si no hay ninguno, con un archivo de prueba de 512 MB (que se borra).
inline double medir_disco(const Disco & d, const fs::path & modelos, std::string & err) {
    std::error_code ec;
    fs::path grande;
    uint64_t tam = 512ull << 20;
    for (fs::recursive_directory_iterator it(modelos, fs::directory_options::skip_permission_denied, ec), fin; !ec && it != fin; it.increment(ec)) {
        std::error_code e2;
        if (!it->is_regular_file(e2)) continue;
        const uint64_t n = it->file_size(e2);
        if (!e2 && n > tam && termina(minus(ruta_txt(it->path())), ".gguf")) { tam = n; grande = it->path(); }
    }
    if (!grande.empty()) return medir_lectura(grande);
    if (d.libre < (3ull << 30)) { err = "it's full"; return 0; }
    if (!se_puede_escribir(modelos, err)) return 0;
    const fs::path f = modelos / ".cece-velocidad";
    bool bien = true;
    {
        std::ofstream o(f, std::ios::binary | std::ios::trunc);
        std::vector<uint64_t> b((8u << 20) / 8);
        uint64_t x = 88172645463325252ull;
        for (auto & v : b) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; v = x; }  // (al azar: hay discos que comprimen)
        for (int i = 0; i < 64 && o; ++i) { b[0] = (uint64_t) i; o.write((const char *) b.data(), (std::streamsize) (b.size() * 8)); }
        bien = (bool) o;
    }
#if !defined(_WIN32)
    if (const int h = open(f.c_str(), O_RDONLY); h >= 0) { fsync(h); close(h); }
#endif
    const double v = bien ? medir_lectura(f) : 0;
    if (!bien) err = "I can't write in it";
    fs::remove(f, ec);
    return v;
}

// ------------------------------------------------------------------ mover de disco
// Copia un archivo contando lo que va (avance devuelve false para parar).  El destino, con otro nombre hasta que está entero.
inline bool copiar_contando(const fs::path & de, const fs::path & a, const std::function<bool(uint64_t)> & avance, std::string & err) {
    std::error_code ec;
    const uint64_t tam = fs::file_size(de, ec);
    if (ec) { err = "can't read " + ruta_txt(de.filename()); return false; }
    fs::create_directories(a.parent_path(), ec);
    fs::path parte = a;
    parte += ".mudanza";
    fs::remove(parte, ec);
    bool parado = false, ok = false;
#if defined(_WIN32)
    struct Ctx { const std::function<bool(uint64_t)> * avance; bool * parado; uint64_t antes; } ctx{&avance, &parado, 0};
    DWORD e = 0;
    // (los grandes, sin pasar por la caché de Windows: es más rápido y no echa a los demás de la RAM.  Donde no se puede, normal)
    for (const DWORD modo : {tam > (64ull << 20) ? (DWORD) COPY_FILE_NO_BUFFERING : (DWORD) 0, (DWORD) 0}) {
        BOOL cancelar = FALSE;
        ctx.antes = 0;
        ok = CopyFileExW(de.wstring().c_str(), parte.wstring().c_str(),
                         [](LARGE_INTEGER, LARGE_INTEGER van, LARGE_INTEGER, LARGE_INTEGER, DWORD, DWORD, HANDLE, HANDLE, LPVOID p) -> DWORD {
                             auto & c = *(Ctx *) p;
                             const uint64_t v = (uint64_t) van.QuadPart;
                             const bool sigue = (*c.avance)(v - c.antes);
                             c.antes = v;
                             if (!sigue) { *c.parado = true; return PROGRESS_CANCEL; }
                             return PROGRESS_CONTINUE;
                         },
                         &ctx, &cancelar, modo) != 0;
        e = ok ? 0 : GetLastError();
        if (ok || parado || modo == 0 || (e != ERROR_INVALID_PARAMETER && e != ERROR_NOT_SUPPORTED && e != ERROR_INVALID_FUNCTION)) break;
    }
    if (!ok && !parado) {
        err = e == ERROR_DISK_FULL || e == ERROR_HANDLE_DISK_FULL ? "the disk is full" : fmt("Windows couldn't copy %s (error %lu)", ruta_txt(de.filename()).c_str(), (unsigned long) e);
    }
#else
    {
        const int i = open(de.c_str(), O_RDONLY), o = open(parte.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        std::vector<char> b(8u << 20);
        ok = i >= 0 && o >= 0;
        if (!ok) err = std::string("can't copy ") + ruta_txt(de.filename()) + ": " + std::strerror(errno);
        while (ok) {
            const ssize_t n = read(i, b.data(), b.size());
            if (n == 0) break;
            if (n < 0) { if (errno == EINTR) continue; err = std::string("can't read ") + ruta_txt(de.filename()) + ": " + std::strerror(errno); ok = false; break; }
            for (ssize_t k = 0; k < n && ok;) {
                const ssize_t w = write(o, b.data() + k, (size_t) (n - k));
                if (w < 0) { if (errno == EINTR) continue; err = errno == ENOSPC ? "the disk is full" : std::string("can't write: ") + std::strerror(errno); ok = false; }
                else k += w;
            }
            if (ok && !avance((uint64_t) n)) { parado = true; ok = false; }
        }
        if (o >= 0) {
            if (ok && fsync(o) != 0 && errno != EINVAL && errno != ENOTSUP) { err = std::string("can't write: ") + std::strerror(errno); ok = false; }
            close(o);
        }
        if (i >= 0) close(i);
    }
#endif
    if (ok && fs::file_size(parte, ec) != tam) { err = ruta_txt(de.filename()) + " wasn't copied whole"; ok = false; }
    // Y que se lea lo mismo: 64 trozos repartidos y los dos extremos.
    if (ok) {
        std::ifstream x(de, std::ios::binary), y(parte, std::ios::binary);
        std::vector<char> p(1u << 20), q(p.size());
        for (int k = 0; k <= 64 && ok; ++k) {
            const uint64_t donde = tam > p.size() ? (tam - p.size()) / 64 * (uint64_t) k : 0;
            x.clear(); y.clear();
            x.seekg((std::streamoff) (k == 64 && tam > p.size() ? tam - p.size() : donde));
            y.seekg((std::streamoff) (k == 64 && tam > p.size() ? tam - p.size() : donde));
            x.read(p.data(), (std::streamsize) p.size());
            y.read(q.data(), (std::streamsize) q.size());
            if (x.gcount() != y.gcount() || std::memcmp(p.data(), q.data(), (size_t) x.gcount()) != 0) { err = "the copy of " + ruta_txt(de.filename()) + " isn't the same as the original"; ok = false; }
            if (tam <= p.size()) break;
        }
    }
    if (ok) {
        fs::rename(parte, a, ec);
        if (ec) { err = "couldn't rename " + ruta_txt(parte.filename()) + ": " + ec.message(); ok = false; }
    }
    if (!ok) fs::remove(parte, ec);
    if (parado) err = "stopped: everything is still where it was";
    return ok;
}

// Lo que se mueve: cada archivo con su destino.  Los de trabajo de Magnitude (.storage-probe, .lock) no: los rehace.
struct Mudanza {
    std::vector<std::pair<fs::path, fs::path>> archivos;
    std::set<fs::path> dejar;         // se copian, pero el original se queda (lo usa también otro modelo)
    std::vector<fs::path> sobras;     // de trabajo: se borran con el original
    fs::path carpeta;                 // la que queda vacía al acabar (o nada)
    uint64_t bytes = 0;
};
inline bool es_de_trabajo(const fs::path & p) {
    const std::string n = ruta_txt(p.filename());
    return contiene(n, ".storage-probe") || n == ".lock" || termina(n, ".mudanza") || contiene(ruta_txt(p.parent_path().filename()), ".locks");
}
inline Mudanza mudanza_de_carpeta(const fs::path & de, const fs::path & a) {
    Mudanza m;
    std::error_code ec;
    m.carpeta = de;
    for (fs::recursive_directory_iterator it(de, fs::directory_options::skip_permission_denied, ec), fin; !ec && it != fin; it.increment(ec)) {
        std::error_code e2;
        if (!it->is_regular_file(e2)) continue;
        if (es_de_trabajo(it->path())) { m.sobras.push_back(it->path()); continue; }
        m.archivos.push_back({it->path(), a / it->path().lexically_relative(de)});
        m.bytes += (uint64_t) it->file_size(e2);
    }
    return m;
}

// Al acabar: fuera los archivos de trabajo y las carpetas que quedaron vacías.
inline void limpiar_mudanza(const Mudanza & m) {
    std::error_code ec;
    for (const auto & f : m.sobras) fs::remove(f, ec);
    if (m.carpeta.empty()) return;
    std::vector<fs::path> dirs;
    for (fs::recursive_directory_iterator it(m.carpeta, ec), fin; !ec && it != fin; it.increment(ec)) if (it->is_directory(ec)) dirs.push_back(it->path());
    std::sort(dirs.begin(), dirs.end(), [](const fs::path & x, const fs::path & y) { return x.native().size() > y.native().size(); });  // (de dentro afuera)
    dirs.push_back(m.carpeta);
    for (const auto & d : dirs) if (fs::is_empty(d, ec) && !ec) fs::remove(d, ec);
}

// Copia todo y solo entonces borra los originales (salvo `conservar`).  Si algo falla, lo copiado se quita y todo sigue donde estaba.
// `cuenta`: cada cierto tiempo, el tanto por ciento y a cuánto va.  `seguir`: false para dejarlo.
inline bool hacer_mudanza(const Mudanza & m, bool conservar, const std::function<void(double, double)> & cuenta, const std::function<bool()> & seguir,
                          const std::function<bool()> & confirmar_copia, std::vector<fs::path> & sin_borrar, std::string & err) {
    std::error_code ec;
    uint64_t van = 0;
    const auto t0 = std::chrono::steady_clock::now();
    auto dicho = t0 - std::chrono::seconds(1);
    std::vector<fs::path> hechos, nuevas;  // los archivos copiados y las carpetas que hubo que crear
    for (const auto & par : m.archivos) {
        std::vector<fs::path> v;
        for (fs::path p = par.second.parent_path(); !p.empty() && !fs::exists(p, ec) && p != p.parent_path(); p = p.parent_path()) v.push_back(p);
        for (auto it = v.rbegin(); it != v.rend(); ++it) if (std::find(nuevas.begin(), nuevas.end(), *it) == nuevas.end()) nuevas.push_back(*it);
    }
    const auto deshacer = [&] {
        for (const auto & f : hechos) fs::remove(f, ec);
        for (auto it = nuevas.rbegin(); it != nuevas.rend(); ++it) if (fs::is_empty(*it, ec) && !ec) fs::remove(*it, ec);
    };
    for (const auto & [de, a] : m.archivos) {
        if (fs::exists(a, ec) && fs::file_size(a, ec) == fs::file_size(de, ec)) { van += (uint64_t) fs::file_size(de, ec); continue; }  // (ya estaba)
        const bool ok = copiar_contando(de, a, [&](uint64_t n) {
            van += n;
            const auto t = std::chrono::steady_clock::now();
            if (t - dicho > std::chrono::milliseconds(300)) {
                dicho = t;
                const double s = std::chrono::duration<double>(t - t0).count();
                if (cuenta) cuenta(m.bytes > 0 ? 100.0 * (double) van / (double) m.bytes : 0, s > 0 ? (double) van / s / 1e9 : 0);
            }
            return seguir();
        }, err);
        if (!ok) { deshacer(); return false; }
        hechos.push_back(a);
    }
    if (cuenta) cuenta(100, 0);
    if (confirmar_copia && !confirmar_copia()) { err = "the copy can't be opened"; deshacer(); return false; }
    if (conservar) return true;
    for (const auto & [de, a] : m.archivos) if (!m.dejar.count(de) && !fs::remove(de, ec) && fs::exists(de, ec)) sin_borrar.push_back(de);
    limpiar_mudanza(m);
    return true;
}

}  // namespace cece
