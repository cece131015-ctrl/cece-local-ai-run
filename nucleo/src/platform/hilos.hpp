// nucleo/src/platform/hilos.hpp - grupo de hilos fijo para repartir el trabajo de la CPU.
//
// Entre dos repartos los hilos esperan girando un momento (el siguiente reparto suele llegar en microsegundos) y
// después se duermen, para no gastar CPU cuando el motor está parado.
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#include <immintrin.h>
#define CECE_PAUSA() _mm_pause()
#else
#define CECE_PAUSA() std::this_thread::yield()
#endif

namespace cece::nucleo {

class Hilos {
  public:
    explicit Hilos(int n = 0) { iniciar(n); }
    ~Hilos() { parar(); }
    Hilos(const Hilos &) = delete;
    Hilos & operator=(const Hilos &) = delete;

    void iniciar(int n) {
        parar();
        if (n <= 0) n = (int) std::max(1u, std::thread::hardware_concurrency());
        n_ = std::min(n, 0xFFFF);
        salir_ = false;
        for (int i = 1; i < n_; ++i) trabajadores_.emplace_back([this, i] { bucle(i); });
    }

    int n() const { return n_; }

    // Reparte [0, total) en trozos y llama fn(desde, hasta, hilo) en todos los hilos (también en el que llama).
    // `por_hilo`: en cuántos trozos (como poco) se parte el trabajo de cada hilo; más trozos reparten mejor cuando unos
    // cuestan más que otros (la atención con máscara causal, expertos con más tokens).
    void para(int64_t total, const std::function<void(int64_t, int64_t, int)> & fn, int64_t trozo_min = 1, int por_hilo = 4) {
        if (total <= 0) return;
        const int usar = (int) std::min<int64_t>(n_, std::max<int64_t>(1, total / std::max<int64_t>(1, trozo_min)));
        if (usar <= 1 || dentro_) {  // también si se llama desde dentro de otro reparto
            fn(0, total, 0);
            return;
        }
        // Trozos pequeños y reparto dinámico: un núcleo lento (E-core, otro programa) no frena a todos.
        trozo_ = std::max<int64_t>(trozo_min, (total + (int64_t) usar * por_hilo - 1) / ((int64_t) usar * por_hilo));
        tarea_ = &fn;
        total_ = total;
        siguiente_.store(0, std::memory_order_relaxed);
        pendientes_.store(usar - 1, std::memory_order_relaxed);
        {
            // La generación lleva dentro cuántos hilos trabajan en ella: cada hilo lee las dos cosas de una vez.  (Si
            // las leyera por separado, un hilo que no trabajaba en un reparto podría ver ya los hilos del siguiente,
            // trabajar en él dos veces y restar de más: el que reparte volvería antes de que acaben los demás, que
            // seguirían con datos que ya no existen.  Con 2 hilos no pasa nunca; con muchos, de vez en cuando.)
            std::lock_guard<std::mutex> l(m_);
            const uint64_t g = generacion_.load(std::memory_order_relaxed) >> 16;
            generacion_.store(((g + 1) << 16) | (uint64_t) usar, std::memory_order_release);
        }
        if (dormidos_.load(std::memory_order_acquire) > 0) cv_.notify_all();
        dentro_ = true;
        trabajar(0);
        dentro_ = false;
        while (pendientes_.load(std::memory_order_acquire) > 0) CECE_PAUSA();
    }

  private:
    int n_ = 1;
    std::vector<std::thread> trabajadores_;
    std::mutex m_;
    std::condition_variable cv_;
    const std::function<void(int64_t, int64_t, int)> * tarea_ = nullptr;
    int64_t total_ = 0, trozo_ = 1;
    std::atomic<int64_t> siguiente_{0};
    std::atomic<int> pendientes_{0}, dormidos_{0};
    std::atomic<uint64_t> generacion_{0};  // (número de reparto << 16) | hilos que trabajan en él
    std::atomic<bool> salir_{false};
    static inline thread_local bool dentro_ = false;

    void trabajar(int hilo) {
        for (;;) {
            const int64_t a = siguiente_.fetch_add(trozo_, std::memory_order_relaxed);
            if (a >= total_) break;
            (*tarea_)(a, std::min(total_, a + trozo_), hilo);
        }
    }

    void bucle(int hilo) {
        uint64_t vista = 0;
        for (;;) {
            // Gira un rato esperando el siguiente reparto; si no llega, a dormir.
            const auto limite = std::chrono::steady_clock::now() + std::chrono::microseconds(300);
            int vueltas = 0;
            while (generacion_.load(std::memory_order_acquire) == vista && !salir_.load(std::memory_order_relaxed)) {
                CECE_PAUSA();
                if ((++vueltas & 255) == 0 && std::chrono::steady_clock::now() > limite) {
                    std::unique_lock<std::mutex> l(m_);
                    dormidos_.fetch_add(1);
                    cv_.wait(l, [&] { return salir_.load() || generacion_.load() != vista; });
                    dormidos_.fetch_sub(1);
                    break;
                }
            }
            if (salir_.load()) return;
            vista = generacion_.load(std::memory_order_acquire);
            if (hilo >= (int) (vista & 0xFFFF)) continue;  // esta vez no hace falta este hilo
            dentro_ = true;
            trabajar(hilo);
            dentro_ = false;
            pendientes_.fetch_sub(1, std::memory_order_acq_rel);
        }
    }

    void parar() {
        {
            std::lock_guard<std::mutex> l(m_);
            salir_ = true;
        }
        cv_.notify_all();
        for (auto & t : trabajadores_) t.join();
        trabajadores_.clear();
        // Sin reparto pendiente: un hilo nuevo (que no ha visto ninguno) no debe tomar el último por uno suyo.
        generacion_.store(0);
        salir_ = false;
    }
};

}  // namespace cece::nucleo
