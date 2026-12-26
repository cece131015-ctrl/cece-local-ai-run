// cece-local-ai-run — si el motor se cierra de golpe, la app lo abre otra vez sola (como mucho 3 veces en 10 minutos: si se
// cierra siempre, lo dice).  El registro de la vez que se cerró queda en «app-motor-anterior.log», con el código de salida.
#pragma once

#include <chrono>
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

struct Reabrir {
    std::vector<std::chrono::steady_clock::time_point> veces;
    bool toca() {
        const auto ahora = std::chrono::steady_clock::now();
        std::vector<std::chrono::steady_clock::time_point> cerca;
        for (const auto & v : veces)
            if (ahora - v < std::chrono::minutes(10)) cerca.push_back(v);
        veces = cerca;
        if (veces.size() >= 3) return false;
        veces.push_back(ahora);
        return true;
    }
    // La línea que se añade al registro de la vez que se cerró.
    static std::string nota(const std::string & motivo, bool reabre) {
        char hora[32] = "";
        const std::time_t t = std::time(nullptr);
        if (const std::tm * l = std::localtime(&t)) std::strftime(hora, sizeof hora, "%Y-%m-%d %H:%M:%S", l);
        return "\n[Cece app] " + std::string(hora) + " · the engine closed by itself (" + motivo + ")" + (reabre ? " · opened again\n" : "\n");
    }
};
