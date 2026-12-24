// monitor.hpp - 📈 monitor del equipo para el panel: CPU, RAM, VRAM y tok/s, una muestra por segundo (los últimos 2
// minutos).  La VRAM se lee de cada gráfica que usa el programa (ggml la pregunta al controlador).
#pragma once

#include "hardware.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <deque>
#include <mutex>
#include <thread>

#if defined(_WIN32)
#elif defined(__APPLE__)
#include <mach/mach_host.h>
#include <mach/processor_info.h>
#endif

namespace cece {

struct MuestraEquipo {
    int64_t t = 0;           // ms desde que arrancó el monitor
    double cpu = 0;          // % de uso de la CPU (todo el equipo)
    uint64_t ram_total = 0, ram_libre = 0;
    std::vector<uint64_t> vram_total, vram_libre;
    double tok_s = 0;        // escribiendo ahora (0 si no)
    int peticiones = 0;      // en marcha
};

class Monitor {
  public:
    explicit Monitor(const Equipo & e) : gpus_(e.gpus) {
        t0_ = std::chrono::steady_clock::now();
        hilo_ = std::thread([this] { bucle(); });
    }
    ~Monitor() {
        salir_ = true;
        if (hilo_.joinable()) hilo_.join();
    }
    // 🎮 Se eligieron otras gráficas: las que se miran desde ahora (lo de antes era de otras y se olvida).
    void graficas(const std::vector<Gpu> & v) {
        std::lock_guard<std::mutex> l(mu_);
        gpus_ = v;
        muestras_.clear();
    }
    // Lo apuntan las peticiones mientras escriben.
    std::atomic<int> activas{0};
    void apuntar_tok_s(double v) {
        std::lock_guard<std::mutex> l(mu_);
        tok_s_ = v;
        ultimo_tok_ = std::chrono::steady_clock::now();
    }

    nlohmann::json json(size_t ultimas = 120) {
        std::lock_guard<std::mutex> l(mu_);
        nlohmann::json j;
        j["cpu"] = nlohmann::json::array();
        j["ram"] = nlohmann::json::array();
        j["tok_s"] = nlohmann::json::array();
        j["t"] = nlohmann::json::array();
        nlohmann::json vr = nlohmann::json::array();
        const size_t desde = muestras_.size() > ultimas ? muestras_.size() - ultimas : 0;
        for (size_t i = desde; i < muestras_.size(); ++i) {
            const auto & m = muestras_[i];
            j["t"].push_back(m.t);
            j["cpu"].push_back(std::round(m.cpu * 10) / 10);
            j["ram"].push_back(m.ram_total ? std::round(1000.0 * (double) (m.ram_total - m.ram_libre) / (double) m.ram_total) / 10 : 0);
            j["tok_s"].push_back(std::round(m.tok_s * 10) / 10);
            nlohmann::json v = nlohmann::json::array();
            for (size_t g = 0; g < m.vram_total.size(); ++g)
                v.push_back(m.vram_total[g] ? std::round(1000.0 * (double) (m.vram_total[g] - m.vram_libre[g]) / (double) m.vram_total[g]) / 10 : 0);
            vr.push_back(v);
        }
        j["vram"] = vr;
        if (!muestras_.empty()) {
            const auto & m = muestras_.back();
            j["ahora"] = {{"cpu", m.cpu}, {"ram_total", m.ram_total}, {"ram_libre", m.ram_libre}, {"tok_s", m.tok_s}, {"peticiones", m.peticiones}};
            nlohmann::json gs = nlohmann::json::array();
            for (size_t g = 0; g < gpus_.size() && g < m.vram_total.size(); ++g)
                gs.push_back({{"nombre", gpus_[g].descripcion.empty() ? gpus_[g].nombre : gpus_[g].descripcion}, {"backend", gpus_[g].backend},
                              {"total", m.vram_total[g]}, {"libre", m.vram_libre[g]}, {"integrada", gpus_[g].integrada}});
            j["ahora"]["gpus"] = gs;
        }
        return j;
    }

  private:
    std::thread hilo_;
    std::atomic<bool> salir_{false};
    std::mutex mu_;
    std::vector<Gpu> gpus_;
    std::deque<MuestraEquipo> muestras_;
    double tok_s_ = 0;
    std::chrono::steady_clock::time_point t0_, ultimo_tok_{};
    uint64_t ocupado_ant_ = 0, total_ant_ = 0;

    // Tiempos acumulados de la CPU (ocupado, total).
    bool tiempos_cpu(uint64_t & ocupado, uint64_t & total) {
#if defined(_WIN32)
        FILETIME idle, kern, user;
        if (!GetSystemTimes(&idle, &kern, &user)) return false;
        auto u = [](const FILETIME & f) { return ((uint64_t) f.dwHighDateTime << 32) | f.dwLowDateTime; };
        total = u(kern) + u(user);  // el tiempo de núcleo incluye el ocioso
        ocupado = total - u(idle);
        return true;
#elif defined(__APPLE__)
        natural_t n = 0;
        processor_info_array_t info;
        mach_msg_type_number_t cuenta;
        if (host_processor_info(mach_host_self(), PROCESSOR_CPU_LOAD_INFO, &n, &info, &cuenta) != KERN_SUCCESS) return false;
        ocupado = total = 0;
        for (natural_t i = 0; i < n; ++i) {
            const integer_t * c = &info[i * CPU_STATE_MAX];
            const uint64_t o = (uint64_t) c[CPU_STATE_USER] + c[CPU_STATE_SYSTEM] + c[CPU_STATE_NICE];
            ocupado += o;
            total += o + (uint64_t) c[CPU_STATE_IDLE];
        }
        vm_deallocate(mach_task_self(), (vm_address_t) info, cuenta * sizeof(integer_t));
        return true;
#else
        std::ifstream f("/proc/stat");
        std::string cpu;
        uint64_t v[10] = {0};
        if (!(f >> cpu) || cpu != "cpu") return false;
        for (auto & x : v) f >> x;
        const uint64_t ocioso = v[3] + v[4];
        total = 0;
        for (auto x : v) total += x;
        total -= v[8] + v[9];  // guest ya va en user
        ocupado = total - ocioso;
        return true;
#endif
    }

    void bucle() {
        while (!salir_) {
            MuestraEquipo m;
            m.t = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0_).count();
            uint64_t o = 0, t = 0;
            if (tiempos_cpu(o, t)) {
                if (total_ant_ && t > total_ant_) m.cpu = 100.0 * (double) (o - ocupado_ant_) / (double) (t - total_ant_);
                ocupado_ant_ = o;
                total_ant_ = t;
            }
            leer_ram(m.ram_total, m.ram_libre);
            std::vector<Gpu> gpus;
            {
                std::lock_guard<std::mutex> l(mu_);
                gpus = gpus_;
            }
            for (const auto & g : gpus) {
                size_t libre = 0, total = 0;
                if (g.dev) ggml_backend_dev_memory(g.dev, &libre, &total);
                m.vram_total.push_back(total);
                m.vram_libre.push_back(libre);
            }
            m.peticiones = activas.load();
            {
                std::lock_guard<std::mutex> l(mu_);
                if (gpus.size() != gpus_.size()) continue;  // (se acaban de cambiar)
                const bool reciente = std::chrono::steady_clock::now() - ultimo_tok_ < std::chrono::seconds(2);
                m.tok_s = reciente ? tok_s_ : 0;
                muestras_.push_back(std::move(m));
                if (muestras_.size() > 600) muestras_.pop_front();
            }
            for (int i = 0; i < 10 && !salir_; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
};

}  // namespace cece
