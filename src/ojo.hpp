// ojo.hpp - 🎥 El modo en directo: la pantalla se mira sin parar, como un vídeo, y no con fotos sueltas.
//
// Un hilo mira la pantalla varias veces por segundo mientras alguien la necesita (un agente trabajando o la vista en directo
// del panel).  Todo queda en la memoria: no se guarda ninguna imagen en el disco ni en el chat.  El modelo recibe siempre lo
// que hay en ese momento y, tras cada acción, se espera a que la pantalla se quede quieta (no un tiempo fijo): si la app
// responde en 80 ms, se sigue a los 80 ms.
//
// Tú mandas: si mueves el ratón, el agente espera a que acabes; Esc dos veces seguidas (Windows) o el ratón en la esquina de
// arriba a la izquierda lo paran.
#pragma once

#include "equipo.hpp"
#include "imagenes.hpp"

#include <array>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace cece {

class Ojo {
  public:
    static Ojo & uno() {
        static Ojo o;
        return o;
    }
    Ojo() { (void) equipo::estado(); (void) equipo::frenado(); }  // (al cerrar el programa, que duren más que el hilo)
    ~Ojo() {
        salir_ = true;
        if (hilo_.joinable()) hilo_.join();
    }

    // Mientras exista uno, se está mirando (y Esc dos veces para al agente).
    struct Sesion {
        Sesion() { ++uno().sesiones_; uno().empezar(); }
        ~Sesion() { --uno().sesiones_; }
        Sesion(const Sesion &) = delete;
        Sesion & operator=(const Sesion &) = delete;
    };

    struct Fotograma {
        equipo::Imagen im;
        uint64_t numero = 0;  // cambia cuando cambia la pantalla
    };

    // Lo que hay ahora en la pantalla.
    bool ahora(Fotograma & f, int lado, std::string & err) {
        empezar();
        {
            std::unique_lock<std::mutex> l(mu_);
            cv_.wait_for(l, std::chrono::milliseconds(1500), [&] { return lado_ >= lado && visto_ > 0 && ms() - visto_ < 700; });
            if (visto_ > 0 && ms() - visto_ < 3000) {
                f.im = im_;
                f.numero = numero_;
            }
            err = err_;
        }
        if (f.im.ancho <= 0) {  // (aún no hay nada del hilo: se mira aquí)
            equipo::Imagen g;
            if (!equipo::capturar(g, err)) return false;
            f.im = std::move(g);
        }
        f.im = equipo::reducir(f.im, lado);
        apuntar_escala(f.im);
        err.clear();
        return true;
    }

    // Espera (como mucho `max_ms`) a que la pantalla cambie desde `tras`.
    bool siguiente(uint64_t tras, int max_ms, Fotograma & f) {
        empezar();
        std::unique_lock<std::mutex> l(mu_);
        const bool hay = cv_.wait_for(l, std::chrono::milliseconds(max_ms), [&] { return numero_ > tras && im_.ancho > 0; });
        if (!hay) return false;
        f.im = im_;
        f.numero = numero_;
        return true;
    }

    struct Reposo {
        int cambios = 0, ms = 0;
        bool quieta = false;
    };
    // Tras una acción: hasta que la pantalla lleve un momento sin cambiar (o `max_ms`: un vídeo no para nunca).
    Reposo reposar(uint64_t desde, int max_ms) {
        empezar();
        Reposo r;
        const int64_t t0 = ms();
        std::unique_lock<std::mutex> l(mu_);
        while (!equipo::frenado().load() && !g_parar.load()) {
            const int64_t ya = ms();
            r.cambios = (int) (numero_ - std::min(numero_, desde));
            // (si no ha cambiado nada, se le da un poco más de tiempo a reaccionar)
            const int64_t quieta = ya - std::max(cambio_, t0);
            if (quieta >= (r.cambios > 0 ? 260 : 450)) { r.quieta = true; break; }
            if (ya - t0 >= max_ms) break;
            cv_.wait_for(l, std::chrono::milliseconds(60));
        }
        r.ms = (int) (ms() - t0);
        return r;
    }
    uint64_t numero() {
        std::lock_guard<std::mutex> l(mu_);
        return numero_;
    }

    // ✋ El ratón: ¿lo está moviendo el usuario?  Las manos del agente se avisan con `manos`.
    struct Manos {
        Manos() { uno().manos_ = true; }
        ~Manos() { uno().manos_hasta_ = ms() + 250; ++uno().veces_; uno().manos_ = false; }
    };
    // Espera a que el usuario deje el ratón (como mucho `max_ms`).  true: hubo que esperar.
    bool ceder(int max_ms) {
        bool espero = false;
        const int64_t t0 = ms();
        while (ms() - usuario_ < 1200 && ms() - t0 < max_ms && !equipo::frenado().load() && !g_parar.load()) {
            espero = true;
            equipo::dormir_ms(100);
        }
        return espero;
    }
    static int64_t ms() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    static void teclas_mias(const std::string & combo) {  // (si el agente pulsa Esc, no es el usuario parándolo)
        const std::string c = minus(combo);
        if (contiene(c, "esc")) uno().esc_mio_ = ms() + 1200;
    }

    // Un número pequeño por trozo de pantalla (64×36): para saber si cambió sin comparar píxel a píxel.
    using Firma = std::array<uint8_t, 64 * 36>;
    static Firma firma(const equipo::Imagen & im) {
        std::array<uint32_t, 64 * 36> s{}, n{};
        for (int y = 0; y < im.alto; y += 2) {
            const int fy = y * 36 / std::max(1, im.alto);
            for (int x = 0; x < im.ancho; x += 2) {
                const uint8_t * p = &im.rgb[((size_t) y * im.ancho + x) * 3];
                const size_t k = (size_t) fy * 64 + (size_t) (x * 64 / std::max(1, im.ancho));
                s[k] += (uint32_t) p[0] * 3 + (uint32_t) p[1] * 6 + p[2];
                ++n[k];
            }
        }
        Firma f{};
        for (size_t k = 0; k < f.size(); ++k) f[k] = n[k] ? (uint8_t) (s[k] / (n[k] * 10)) : 0;
        return f;
    }
    // Un solo trozo que cambia es el cursor que parpadea o el reloj: no cuenta.
    static bool distinta(const Firma & a, const Firma & b) {
        int c = 0;
        for (size_t k = 0; k < a.size(); ++k)
            if (std::abs((int) a[k] - (int) b[k]) > 3 && ++c >= 2) return true;
        return false;
    }

  private:
    std::mutex mu_, mu_hilo_;
    std::condition_variable cv_;
    std::thread hilo_;
    std::atomic<bool> salir_{false}, andando_{false}, manos_{false};
    std::atomic<int> sesiones_{0}, veces_{0};
    std::atomic<int64_t> pedido_{0}, usuario_{-100000}, manos_hasta_{0}, esc_mio_{0};
    equipo::Imagen im_;
    Firma firma_{};
    uint64_t numero_ = 0;
    int64_t visto_ = 0, cambio_ = 0;
    int lado_ = 1280;
    std::string err_;

    static void apuntar_escala(const equipo::Imagen & im) {
        int w = 0, h = 0;
        if (!equipo::tamano(w, h)) return;
        equipo::Estado & e = equipo::estado();
        std::lock_guard<std::mutex> l(e.mu);
        e.pant_w = w;
        e.pant_h = h;
        e.cap_w = im.ancho;
        e.cap_h = im.alto;
    }

    void empezar() {
        pedido_ = ms();
        if (andando_) return;
        std::lock_guard<std::mutex> l(mu_hilo_);
        if (andando_) return;
        std::string nada;
        if (!equipo::disponible(nada)) return;
        if (hilo_.joinable()) hilo_.join();
        andando_ = true;
        hilo_ = std::thread([this] { mirar(); });
    }

    void mirar() {
        int mx = 0, my = 0;
        int64_t esc = 0, desde = 0;
        int veces = veces_;
        equipo::posicion(mx, my);
#if defined(_WIN32)
        (void) GetAsyncKeyState(VK_ESCAPE);
#endif
        // Las manos se miran mucho más a menudo que la pantalla: dos Esc rápidos no pueden contar como uno.
        const auto manos_del_usuario = [&]() {
            const int64_t t0 = ms();
            // ✋ ¿El ratón se movió sin que lo moviera el agente?
            int x = mx, y = my;
            if (equipo::posicion(x, y)) {
                const bool mio = veces != veces_;  // (lo movió el agente desde la última vez)
                veces = veces_;
                const bool movido = std::abs(x - mx) + std::abs(y - my) > 12;
                if (!manos_ && !mio && t0 > manos_hasta_ && movido) usuario_ = t0;
                if (mio || manos_ || movido || t0 - desde >= 150) {  // (se compara con hace un momento: que también cuente moverlo despacio)
                    mx = x;
                    my = y;
                    desde = t0;
                }
                if (sesiones_ > 0 && x <= 1 && y <= 1) equipo::frenado() = true;
            }
#if defined(_WIN32)
            if ((GetAsyncKeyState(VK_ESCAPE) & 1) && t0 > esc_mio_ && sesiones_ > 0) {
                if (esc > 0 && t0 - esc < 800) { equipo::frenado() = true; esc = 0; }
                else esc = t0;
            }
#else
            (void) esc;
#endif
        };
        while (!salir_ && (sesiones_ > 0 || ms() - pedido_ < 6000)) {
            const int64_t t0 = ms();
            manos_del_usuario();
            equipo::Imagen g;
            std::string err;
            const bool bien = equipo::capturar(g, err);
            if (bien) {
                equipo::Imagen r = equipo::reducir(g, lado_);
                const Firma f = firma(r);
                std::lock_guard<std::mutex> l(mu_);
                const bool cambia = visto_ == 0 || distinta(f, firma_);
                im_ = std::move(r);
                visto_ = ms();
                err_.clear();
                if (cambia) { firma_ = f; ++numero_; cambio_ = visto_; }
            } else {
                std::lock_guard<std::mutex> l(mu_);
                err_ = err;
            }
            cv_.notify_all();
            // Unas 7 veces por segundo; menos si mirar cuesta (en macOS y Wayland lo hace otro programa).
            const int64_t coste = ms() - t0, espera = std::clamp<int64_t>(3 * coste, bien ? 110 : 700, 1500);
            for (int64_t t = 0; t < espera && !salir_; t += 30) {
                equipo::dormir_ms((int) std::min<int64_t>(30, espera - t));
                manos_del_usuario();
            }
        }
        andando_ = false;
    }
};

}  // namespace cece
