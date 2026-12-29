// velocidades.hpp - 📈 A cuántos tokens por segundo ha escrito cada modelo con cada motor en este equipo.
//
// Se apunta solo, con las respuestas de verdad (y con «bench»).  Sirve para una cosa: cuando dos motores valen para un modelo,
// «auto» se queda con el que aquí ha ido más rápido, y no con el que promete más.
#pragma once

#include "gguf_info.hpp"

#include <ctime>
#include <mutex>
#include <string>

namespace cece::velocidad {

inline fs::path archivo() { return carpeta_datos() / "perfiles" / "velocidades.json"; }
inline std::string clave(const InfoModelo & m) {
    return m.archivos.empty() ? std::string() : ruta_txt(m.archivos[0].filename()) + ":" + std::to_string(m.bytes_total);
}
inline std::mutex & cerrojo() { static std::mutex m; return m; }
inline nlohmann::json leer() {
    std::string t;
    if (leer_archivo(archivo(), t)) try {
        auto j = nlohmann::json::parse(t);
        if (!j.is_object()) return nlohmann::json::object();
        for (auto & [modelo, x] : j.items())  // (el motor rápido tuvo otro nombre hasta la 6.9: su medida es la misma)
            if (x.is_object())
                for (auto it = x.begin(); it != x.end(); ++it)
                    if (it.key().find("maxxer") != std::string::npos) {
                        const auto v = it.value();
                        x.erase(it);
                        if (!x.contains("fast")) x["fast"] = v;
                        break;
                    }
        return j;
    } catch (const std::exception &) {}
    return nlohmann::json::object();
}

inline void apuntar(const std::string & modelo, const std::string & motor, double tok_s, int tokens) {
    if (modelo.empty() || motor.empty() || tokens < 48 || !(tok_s > 0.05)) return;  // (con pocas palabras no se mide nada)
    std::lock_guard<std::mutex> l(cerrojo());
    auto j = leer();
    auto & x = j[modelo][motor];
    const double antes = x.is_object() ? x.value("tok_s", 0.0) : 0.0;
    x = {{"tok_s", antes > 0 ? antes * 0.5 + tok_s * 0.5 : tok_s}, {"cuando", (long long) std::time(nullptr)}};
    std::error_code ec;
    fs::create_directories(archivo().parent_path(), ec);
    (void) escribir_archivo(archivo(), j.dump(1));
}

// El más rápido de los medidos en el último mes que no sea `menos`.  0: ninguno.
inline double mejor(const InfoModelo & m, const std::string & menos, std::string * cual = nullptr) {
    std::lock_guard<std::mutex> l(cerrojo());
    const auto j = leer();
    double v = 0;
    if (const auto it = j.find(clave(m)); it != j.end() && it->is_object())
        for (const auto & [k, x] : it->items())
            if (k != menos && x.is_object() && (long long) std::time(nullptr) - x.value("cuando", 0LL) < 30 * 86400 && x.value("tok_s", 0.0) > v) {
                v = x.value("tok_s", 0.0);
                if (cual) *cual = k;
            }
    return v;
}
inline double de(const InfoModelo & m, const std::string & motor) {
    std::lock_guard<std::mutex> l(cerrojo());
    const auto j = leer();
    const auto it = j.find(clave(m));
    if (it == j.end() || !it->is_object() || !it->contains(motor)) return 0;
    return (*it)[motor].is_object() ? (*it)[motor].value("tok_s", 0.0) : 0.0;
}

}  // namespace cece::velocidad
