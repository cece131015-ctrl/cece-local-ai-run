// app_movil.hpp - 📲 la app de Android (cece.apk): el ordenador la tiene lista para que el móvil la instale desde su web
// (http://PC:8090/app).  La publica GitHub en la versión «android-latest», con un «cece-apk.json» al lado que dice qué versión
// es, cuánto pesa y su SHA-256.  Si falta o hay otra más nueva, se baja al abrir esa página o al usar la app (como mucho se
// mira cada 6 horas; si no hay Internet, vale la que haya).
#pragma once

#include "claves_api.hpp"
#include "util.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

namespace cece::movil {

class AppAndroid {
  public:
    struct Hay {
        fs::path archivo;     // vacío: no la tenemos
        std::string version;  // vacía: no se sabe (la dejó el instalador junto al programa)
        uint64_t bytes = 0;
    };

    // La que hay ahora, sin mirar en Internet.
    Hay hay() const {
        std::lock_guard<std::mutex> l(mu_);
        return leer();
    }
    // Mira si hay otra más nueva y la baja.  Devuelve la que queda.
    Hay al_dia() {
        std::lock_guard<std::mutex> l(mu_);
        toca_ = false;
        Hay h = leer();
        const auto ahora = std::chrono::steady_clock::now();
        if (ahora < otra_vez_) return h;
        const bool bien = bajar(h);
        if (entorno("CECE_PRUEBA_SIN_ESPERA").empty()) otra_vez_ = std::chrono::steady_clock::now() + (bien ? std::chrono::minutes(360) : std::chrono::minutes(1));
        return leer();
    }
    // ¿Hace falta mirar?  (Para no abrir un hilo cada vez que la app pregunta algo.)
    bool toca() {
        std::unique_lock<std::mutex> l(mu_, std::try_to_lock);
        return l.owns_lock() && std::chrono::steady_clock::now() >= otra_vez_ && !toca_.exchange(true);
    }

    // -1, 0 o 1: «6.10.0» es mayor que «6.9.2».
    static int comparar(const std::string & a, const std::string & b) {
        const auto partes = [](const std::string & s) {
            std::vector<long> r;
            for (size_t i = 0; i < s.size();) {
                if (s[i] < '0' || s[i] > '9') { ++i; continue; }
                long n = 0;
                for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i) n = std::min(n * 10 + (s[i] - '0'), 100000000L);
                r.push_back(n);
            }
            r.resize(std::max<size_t>(r.size(), 4));
            return r;
        };
        const auto x = partes(a), y = partes(b);
        return x < y ? -1 : y < x ? 1 : 0;
    }

  private:
    mutable std::mutex mu_;
    std::chrono::steady_clock::time_point otra_vez_{};
    std::atomic<bool> toca_{false};

    static fs::path carpeta() { return carpeta_datos() / "app-android"; }
    static std::string base() {
        const std::string e = entorno("CECE_APK_URL");
        return e.empty() ? "https://github.com/cece131015-ctrl/cece-local-ai-run/releases/download/android-latest" : e;
    }
    static bool curl(const std::string & url, const fs::path & a, int segundos) {
        std::error_code ec;
        fs::remove(a, ec);
        return ejecutar({"curl", "-sS", "-L", "--fail", "--connect-timeout", "8", "--max-time", std::to_string(segundos), "--max-filesize", "104857600", "-o", ruta_txt(a), url}) == 0;
    }
    static Hay leer() {
        std::error_code ec;
        std::string t;
        if (leer_archivo(carpeta() / "cece-apk.json", t)) {
            const auto j = nlohmann::json::parse(t, nullptr, false);
            if (j.is_object()) {
                Hay h{carpeta() / ruta(j.value("archivo", std::string("-"))).filename(), j.value("version", std::string()), j.value("bytes", (uint64_t) 0)};
                if (h.bytes > 0 && fs::file_size(h.archivo, ec) == h.bytes && !ec) return h;
            }
        }
        const fs::path f = carpeta_del_programa() / "cece.apk";  // (la que dejó el instalador)
        const auto n = fs::file_size(f, ec);
        return !ec && n > 10000 ? Hay{f, "", (uint64_t) n} : Hay{};
    }
    static bool bajar(const Hay & h) {
        std::error_code ec;
        const fs::path d = carpeta(), ficha = d / "nueva.json", parte = d / "nueva.apk";
        fs::create_directories(d, ec);
        std::string t, apk;
        const bool hay_ficha = curl(base() + "/cece-apk.json", ficha, 15) && leer_archivo(ficha, t);
        fs::remove(ficha, ec);
        if (!hay_ficha) return false;
        auto j = nlohmann::json::parse(t, nullptr, false);
        if (!j.is_object()) return false;
        const std::string version = j.value("version", std::string()), huella = minus(j.value("sha256", std::string()));
        if (version.empty() || version.size() > 20 || version.find_first_not_of("0123456789.") != std::string::npos || huella.size() != 64) return false;
        if (!h.version.empty() && comparar(version, h.version) <= 0) return true;  // ya está al día
        const bool bien = curl(base() + "/cece.apk", parte, 120) && leer_archivo(parte, apk) && apk.compare(0, 2, "PK") == 0 && sha256_hex(apk) == huella;
        const std::string nombre = "cece-" + version + ".apk";
        if (bien) fs::rename(parte, d / nombre, ec);
        else fs::remove(parte, ec);
        if (!bien || ec) return false;
        if (!escribir_archivo(d / "cece-apk.json", nlohmann::json({{"version", version}, {"bytes", apk.size()}, {"sha256", huella}, {"archivo", nombre}}).dump())) return false;
        for (const auto & e : fs::directory_iterator(d, ec))  // las viejas
            if (e.path().extension() == ".apk" && e.path().filename() != fs::path(nombre)) { std::error_code x; fs::remove(e.path(), x); }
        return true;
    }
};

}  // namespace cece::movil
