// nucleo-prueba: calcula logits con el motor propio y los compara con un archivo de referencia (llama.cpp).
//   nucleo-prueba modelo.gguf [ref.bin] [--uno]   (--uno: token a token, para probar la caché; --ggml: sin los núcleos
//   de filas AVX-512, para comparar)
//   nucleo-prueba modelo.gguf --comparar-nucleos   núcleo de filas (AVX-512) contra los de ggml, con los pesos del modelo
//   nucleo-prueba --turnos                         los turnos de la gráfica y la RAM: Rust contra C++ (casos al azar)
//   nucleo-prueba modelo.gguf --borrador-igual     el borrador propio no deja huella: tras borradores en las posiciones
//                                                  siguientes, lo de verdad da los mismos logits bit a bit
#include "../src/cocina/cocina.hpp"
#include "../src/cocina/turnos.h"
#include "../src/kernels/vulkan/cocinero.hpp"
#include "../src/modelos/modelo.hpp"
#include "../src/kernels/cpu/filas.hpp"
#include <cstdlib>
#include <string>
#include <chrono>
#include <memory>
#include <random>
#include <cmath>
#include <cstdio>
#include <cstring>
using namespace cece::nucleo;

// ⚡ Núcleo de filas contra los de ggml con los pesos del modelo y entradas al azar (1, 3 y 9 tokens): las sumas enteras
// son las mismas, solo cambia el orden de las sumas en float (diferencia relativa ~1e-7).
static int comparar_nucleos(Modelo & m) {
    std::mt19937 g(7);
    std::normal_distribution<float> nd;
    double peor = 0;
    int hechas = 0;
    Hilos h(1);
    for (int il = 0; il < m.hp().n_capas; ++il) {
        const Capa & c = m.capa(il);
        const Peso * ps[] = {&c.wq, &c.wk, &c.wv, &c.wo, &c.ffn_gate, &c.ffn_up, &c.ffn_down, &c.gate_exps, &c.up_exps, &c.down_exps};
        for (const Peso * w : ps) {
            usar_kernels(true, true, true);
            if (w->vacio() || w->gpu || !kernel_filas(w->tipo)) continue;
            const int64_t cols = w->ne[0], filas = std::min<int64_t>(w->ne[1], 256), mat = w->ne[2] > 1 ? il % w->ne[2] : 0;
            for (int nt : {1, 3, 9}) {
                std::vector<float> x((size_t) (cols * nt)), a((size_t) (filas * nt)), b((size_t) (filas * nt));
                for (auto & v : x) v = nd(g) * (float) (1 + g() % 4);
                usar_kernels(true, true, true);
                Entrada e1;
                e1.preparar(h, w->tipo, x.data(), cols, nt, cols);
                e1.filas(*w, w->fila(0, mat), filas, a.data(), filas);
                usar_kernels(false, true, true);
                Entrada e2;
                e2.preparar(h, w->tipo, x.data(), cols, nt, cols);
                for (int64_t r = 0; r < filas; ++r)
                    for (int t = 0; t < nt; ++t) b[(size_t) (t * filas + r)] = e2.dot(*w, w->fila(r, mat), t);
                double md = 0, mx = 0;
                for (size_t i = 0; i < a.size(); ++i) {
                    md = std::max(md, (double) std::fabs(a[i] - b[i]));
                    mx = std::max(mx, (double) std::fabs(b[i]));
                }
                const double rel = md / std::max(1e-6, mx);
                if (rel > 1e-5) std::printf("  capa %d, %s, %d tokens: diferencia %.3g (valores hasta %.3g)\n", il, info_tipo(w->tipo).nombre, nt, md, mx);
                peor = std::max(peor, rel);
                ++hechas;
            }
        }
    }
    usar_kernels(true, true, true);
    if (!hechas) {
        std::printf("núcleo de filas: nada que comparar (sin AVX-512 o sin pesos Q4_K/Q6_K/Q8_0/Q5_0)\n");
        return 0;
    }
    const bool ok = peor < 1e-5;
    std::printf("núcleo de filas: %d comparaciones con ggml, peor diferencia relativa %.2g -> %s\n", hechas, peor, ok ? "IGUAL" : "DISTINTO");
    return ok ? 0 : 2;
}

// 🔁 Los turnos en Rust y en C++ tienen que decidir exactamente lo mismo (si no, el reparto, y con él el texto, cambiaría
// según cómo se compilara).  Casos al azar: VRAM llena o con huecos, calores repetidos, bloqueados, el prompt, el adivino.
static int comparar_turnos() {
    std::mt19937 g(1234);
    int distintos = 0, casos = 0, subidas = 0, en_cpu = 0, adelantos = 0;
    for (int caso = 0; caso < 20000; ++caso) {
        const int nh = 1 + (int) (g() % 64), n = 1 + (int) (g() % 24), capa = (int) (g() % 8);
        std::vector<CeceTurnoHueco> h((size_t) nh);
        for (auto & x : h) {
            x.capa = g() % 5 == 0 ? -1 : (int) (g() % 8);
            x.e = (int) (g() % 128);
            x.calor = (float) (g() % 6) * 0.5f;  // muchos empates a propósito
            x.uso = g() % 50;
            x.bloqueado = g() % 7 == 0;
        }
        std::vector<CeceTurnoExperto> x((size_t) n);
        for (int i = 0; i < n; ++i) {
            x[i].e = i * 3 + (int) (g() % 3);
            x[i].hueco = g() % 3 == 0 ? (int) (g() % nh) : -1;
            x[i].calor = (float) (g() % 8) * 0.5f;
            x[i].bytes = 1000000ull + g() % 30000000ull;
            x[i].forzado = caso % 4 == 0 ? (int) (g() % 3) - 1 : 0;
            x[i].sabe = g() % 10 != 0;
        }
        CeceTurnoPrecios p{8000000ull + g() % 50000000ull, 100000000ull + g() % 400000000ull, 4000000ull + g() % 60000000ull, (int) (g() % 10)};
        auto h1 = h, h2 = h;
        std::vector<CeceTurnoAsignacion> a1((size_t) n), a2((size_t) n);
        const int r1 = cece_turnos_repartir(x.data(), x.size(), h1.data(), h1.size(), capa, &p, a1.data());
        const int r2 = cece_turnos_repartir_cpp(x.data(), x.size(), h2.data(), h2.size(), capa, &p, a2.data());
        bool igual = r1 == r2;
        for (int i = 0; i < n; ++i) igual = igual && a1[i].hueco == a2[i].hueco && a1[i].subir == a2[i].subir;
        for (int j = 0; j < nh; ++j)
            igual = igual && h1[j].capa == h2[j].capa && h1[j].e == h2[j].e && h1[j].bloqueado == h2[j].bloqueado && h1[j].calor == h2[j].calor;
        auto h3 = h, h4 = h;
        std::vector<int32_t> s1((size_t) n), s2((size_t) n);
        const int max = (int) (g() % 4);
        const int q1 = cece_turnos_adelantar(x.data(), x.size(), h3.data(), h3.size(), capa, max, s1.data());
        const int q2 = cece_turnos_adelantar_cpp(x.data(), x.size(), h4.data(), h4.size(), capa, max, s2.data());
        igual = igual && q1 == q2 && s1 == s2;
        for (int j = 0; j < nh; ++j) igual = igual && h3[j].capa == h4[j].capa && h3[j].e == h4[j].e && h3[j].bloqueado == h4[j].bloqueado;
        if (!igual && distintos++ < 5) std::printf("  caso %d: distinto (repartir %d/%d, adelantar %d/%d)\n", caso, r1, r2, q1, q2);
        ++casos;
        subidas += std::max(0, r2);
        for (int i = 0; i < n; ++i) en_cpu += a2[i].hueco < 0;
        adelantos += q2;
    }
    std::printf("turnos (%s): %d casos, %d subidas echando a otro, %d expertos a la CPU, %d adelantos del adivino -> %s\n",
                cece_turnos_motor(), casos, subidas, en_cpu, adelantos, distintos ? "DISTINTO" : "IGUAL");
    return distintos ? 2 : 0;
}

// ⚡ Borrador propio: escribe la caché en posiciones que después se calculan de verdad.  Comprueba que no queda nada de
// él: con borradores delante (de 1 a 4 posiciones) o sin ellos, cada token da los mismos logits bit a bit.
static int borrador_igual(const char * ruta) {
    Modelo m(ruta, 2);
    if (!m.sabe_borrador()) {
        std::printf("%s: sin borrador propio (no tiene expertos o tiene capas recurrentes) IGUAL\n", nombre_arq(m.hp().arq));
        return 0;
    }
    const int V = m.hp().n_vocab;
    std::vector<int32_t> t;
    for (int i = 0; i < 40; ++i) t.push_back((i * 7919 + 13) % V);
    std::vector<int32_t> cand;
    for (int i = 0; i < V; i += 3) cand.push_back(i);
    Estado a = m.nuevo_estado(64), b = m.nuevo_estado(64);
    std::vector<float> la, lb;
    m.evaluar(a, t.data(), 8, la, false);
    m.evaluar(b, t.data(), 8, lb, false);
    for (int i = 8; i < 40; ++i) {
        m.evaluar(a, &t[i], 1, la, false);
        const int p = b.n_pos;
        int32_t x = t[i];
        for (int j = 0; j < 1 + i % 4; ++j) {
            b.n_pos = p + j;
            x = m.borrador(b, x, cand, nullptr);
        }
        b.n_pos = p;
        m.evaluar(b, &t[i], 1, lb, i % 2 == 0);
        if (la.size() != lb.size() || std::memcmp(la.data(), lb.data(), la.size() * sizeof(float))) {
            std::printf("%s: DISTINTO en el token %d\n", nombre_arq(m.hp().arq), i);
            return 2;
        }
    }
    std::printf("%s (borrador con %d expertos): IGUAL\n", nombre_arq(m.hp().arq), m.expertos_borrador());
    return 0;
}

// 🚦 Lote continuo: tres conversaciones escribiendo juntas (evaluar_lote) dan los mismos tokens que cada una sola, y
// sus logits casi iguales (el lote suma en otro orden: diferencias de redondeo).  Mide también la velocidad.
static int lote_igual(const char * ruta) {
    Modelo m(ruta, 2);
    const int V = m.hp().n_vocab, N = 3, pasos = 24;
    std::vector<Estado> solo, junto;
    std::vector<std::vector<int32_t>> sal_solo(N), sal_junto(N);
    std::vector<std::vector<float>> lg_solo(N), lg_junto(N);
    for (int c = 0; c < N; ++c) {
        std::vector<int32_t> pr;
        for (int i = 0; i < 6 + 3 * c; ++i) pr.push_back((i * 7919 + 13 + 101 * c) % V);
        solo.push_back(m.nuevo_estado(64));
        junto.push_back(m.nuevo_estado(64));
        m.evaluar(solo.back(), pr.data(), (int) pr.size(), lg_solo[c], false);
        m.evaluar(junto.back(), pr.data(), (int) pr.size(), lg_junto[c], false);
    }
    auto mejor = [](const std::vector<float> & l, size_t o, size_t n) {
        size_t b = 0;
        for (size_t j = 1; j < n; ++j) if (l[o + j] > l[o + b]) b = j;
        return (int32_t) b;
    };
    double dif = 0, t_solo = 0, t_junto = 0;
    for (int p = 0; p < pasos; ++p) {
        auto t0 = std::chrono::steady_clock::now();
        for (int c = 0; c < N; ++c) {
            const int32_t t = mejor(lg_solo[c], 0, (size_t) V);
            sal_solo[c].push_back(t);
            m.evaluar(solo[c], &t, 1, lg_solo[c], false);
        }
        t_solo += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::vector<Estado *> sts;
        std::vector<int32_t> ts;
        for (int c = 0; c < N; ++c) {
            const int32_t t = mejor(lg_junto[c], 0, (size_t) V);
            sal_junto[c].push_back(t);
            sts.push_back(&junto[c]);
            ts.push_back(t);
        }
        std::vector<float> lg;
        t0 = std::chrono::steady_clock::now();
        m.evaluar_lote(sts, ts.data(), lg);
        t_junto += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        for (int c = 0; c < N; ++c) {
            lg_junto[c].assign(lg.begin() + (long) c * V, lg.begin() + (long) (c + 1) * V);
            for (int j = 0; j < V; ++j) {
                const double a = lg_solo[c][j], b = lg_junto[c][j];
                dif = std::max(dif, std::abs(a - b) / std::max(1.0, std::abs(a)));
            }
        }
    }
    bool igual = true;
    for (int c = 0; c < N; ++c) igual = igual && sal_solo[c] == sal_junto[c];
    std::printf("%s lote de %d: %s (peor diferencia relativa de logits %.1e) · de una en una %.1f tok/s, juntas %.1f tok/s\n",
                nombre_arq(m.hp().arq), N, igual ? "IGUAL" : "DISTINTO", dif, N * pasos / t_solo, N * pasos / t_junto);
    return igual ? 0 : 2;
}

// 🧠 La memoria K/V comprimida (F16 y Q8) frente a la de float: con más de 256 tokens (pasa de bloque), leyendo a trozos y de
// uno en uno, los logits salen casi iguales; copiar un trozo y pasar las filas al formato de ggml y volver no cambia ni un bit.
static int kv_igual(const char * ruta) {
    Modelo m(ruta, 2);
    const int V = m.hp().n_vocab, N = 530;
    std::vector<int32_t> t;
    for (int i = 0; i < N; ++i) t.push_back((i * 7919 + 13) % V);
    std::vector<std::vector<float>> ref;
    bool bien = true;
    uint64_t en_float = 0;
    std::printf("%s memoria K/V:", nombre_arq(m.hp().arq));
    for (const TipoKV tipo : {TipoKV::F32, TipoKV::F16, TipoKV::Q8}) {
        m.usar_kv(tipo);
        Estado st = m.nuevo_estado(N + 8);
        std::vector<std::vector<float>> lgs;
        for (int i = 0; i < N;) {
            const int n = i < 500 ? std::min(100, 500 - i) : 1;
            std::vector<float> lg;
            m.evaluar(st, t.data() + i, n, lg, false);
            lgs.push_back(std::move(lg));
            i += n;
        }
        if (tipo == TipoKV::F32) { ref = lgs; en_float = st.bytes_kv(); std::printf(" F32 %.2f MB", en_float / 1048576.0); continue; }
        double dif = 0, tot = 0;
        for (size_t k = 0; k < ref.size(); ++k)
            for (int j = 0; j < V; ++j) { const double d = ref[k][(size_t) j] - lgs[k][(size_t) j]; dif += d * d; tot += (double) ref[k][(size_t) j] * ref[k][(size_t) j]; }
        dif = std::sqrt(dif / std::max(tot, 1e-30));
        // copiar [40, 500) a otra y comparar las filas; y a ggml y vuelta
        bool exacto = true;
        for (size_t il = 0; il < st.k.size(); ++il)
            for (const LadoKV * x : {&st.k[il], &st.v[il]}) {
                if (x->vacio()) continue;
                LadoKV c, g;
                c.preparar(tipo, x->cabezas(), x->ancho() / x->cabezas());
                g = c;
                c.copiar(*x, 40, 500);
                g.reservar(N);
                const int tg = tipo == TipoKV::F16 ? 1 : x->cabe_en_q8_0() ? 8 : 0;
                std::vector<uint8_t> fila(LadoKV::bytes_fila_ggml(tg, x->ancho()));
                std::vector<float> a((size_t) x->ancho()), b = a, d = a, tmp;
                for (int p = 40; p < 500; ++p) {
                    x->leer(p, a.data());
                    c.leer(p, b.data());
                    x->sacar_ggml(p, tg, fila.data(), tmp);
                    g.poner_ggml(p, tg, fila.data(), tmp);
                    g.leer(p, d.data());
                    exacto = exacto && a == b && (tg == 0 || a == d);
                }
            }
        const double tope = tipo == TipoKV::F16 ? 2e-3 : 3e-2;  // (al azar, un cambio pequeño puede elegir otro experto)
        bien = bien && dif < tope && exacto && (en_float == 0 || st.bytes_kv() < en_float * (tipo == TipoKV::F16 ? 6 : 4) / 10);
        std::printf(" · %s %.2f MB (diferencia %.1e%s)", tipo == TipoKV::F16 ? "F16" : "Q8", st.bytes_kv() / 1048576.0, dif, exacto ? "" : ", copia DISTINTA");
    }
    std::printf(" %s\n", bien ? "BIEN" : "MAL");
    return bien ? 0 : 2;
}

int main(int argc, char ** argv) {
    if (argc >= 3 && !std::strcmp(argv[2], "--kv-igual")) return kv_igual(argv[1]);
    if (argc >= 3 && !std::strcmp(argv[2], "--borrador-igual")) return borrador_igual(argv[1]);
    if (argc >= 3 && !std::strcmp(argv[2], "--lote-igual")) return lote_igual(argv[1]);
    if (argc >= 2 && !std::strcmp(argv[1], "--turnos")) return comparar_turnos();
    if (argc < 2) { std::fprintf(stderr, "uso: nucleo-prueba modelo.gguf [ref.bin] [--uno] [--adivino] [--ggml] [--comparar-nucleos]\n"); return 1; }
    bool uno = false, adiv = false, comparar = false;
    const char * ref = nullptr;
    const char * guardar = nullptr;
    double cocina_mb = -1;
    int generar = 0, extra = 0, hilos = 0, prompt = 0;
    bool gpu = false;
    double vram_mb = 0;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--uno")) uno = true;
        else if (!std::strcmp(argv[i], "--adivino")) adiv = true;
        else if (!std::strcmp(argv[i], "--ggml")) usar_kernels(false, true, true);  // sin los núcleos de filas (comparar)
        else if (!std::strcmp(argv[i], "--ggml-puro")) usar_kernels(false, false, false);  // solo vec_dot de ggml
        else if (!std::strcmp(argv[i], "--comparar-nucleos")) comparar = true;
        else if (!std::strcmp(argv[i], "--cocina") && i + 1 < argc) cocina_mb = std::atof(argv[++i]);
        else if (!std::strcmp(argv[i], "--generar") && i + 1 < argc) generar = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--extra") && i + 1 < argc) extra = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--hilos") && i + 1 < argc) hilos = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--prompt") && i + 1 < argc) prompt = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--gpu")) gpu = true;
        else if (!std::strcmp(argv[i], "--guardar") && i + 1 < argc) guardar = argv[++i];
        else if (!std::strcmp(argv[i], "--vram") && i + 1 < argc) vram_mb = std::atof(argv[++i]);
        else ref = argv[i];
    }
    std::unique_ptr<Cocinero> coc;  // se destruye después de la cocina
    Modelo m(argv[1], hilos);
    if (comparar) return comparar_nucleos(m);
    m.usar_adivino(adiv, extra);
    std::unique_ptr<Cocina> cocina;
    if (cocina_mb >= 0) {
        cocina = std::make_unique<Cocina>(m, (uint64_t) (cocina_mb * 1048576.0));
        m.usar_fuente(cocina.get());
        std::printf("cocina: %d huecos de %.2f MB (expertos del modelo: %.1f MB)\n", cocina->huecos(),
                    cocina->bytes_por_experto() / 1048576.0, cocina->bytes_expertos_modelo() / 1048576.0);
    }
    if (gpu) {
        std::string err;
        coc = Cocinero::crear(-1, (uint64_t) (vram_mb * 1048576.0), err);
        if (!coc) { std::printf("sin gráfica: %s\n", err.c_str()); return 1; }
        const uint64_t reserva = cocina ? coc->limite() / 4 : 0;
        const uint64_t sub = m.usar_gpu(coc.get(), reserva);
        int hg = cocina ? cocina->usar_gpu(coc.get(), coc->libre()) : 0;
        std::printf("gráfica %s: %.1f MB de pesos densos, %d huecos de expertos\n", coc->gpu().nombre.c_str(), sub / 1048576.0, hg);
    }
    if (prompt > 0) {
        Estado st = m.nuevo_estado(prompt + 4);
        std::vector<int32_t> t((size_t) prompt);
        for (int i = 0; i < prompt; ++i) t[i] = (i * 7919 + 13) % m.hp().n_vocab;
        std::vector<float> lg;
        auto t0 = std::chrono::steady_clock::now();
        m.evaluar(st, t.data(), prompt, lg, false);
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("prompt de %d tokens en %.2f s (%.1f tok/s)\n", prompt, s, prompt / s);
        return 0;
    }
    if (generar > 0) {
        // --previo N: antes de escribir, N tokens de contexto (la atención pesa más con contextos largos)
        int previo = 0;
        for (int i = 2; i + 1 < argc; ++i) if (std::string(argv[i]) == "--previo") previo = std::atoi(argv[i + 1]);
        Estado st = m.nuevo_estado(generar + previo + 16);
        std::vector<int32_t> sal = {1, 5, 9, 23};
        for (int i = 0; i < previo; ++i) sal.push_back((i * 7919 + 13) % m.hp().n_vocab);
        std::vector<float> lg;
        m.evaluar(st, sal.data(), (int) sal.size(), lg, false);
        m.rendimiento = {};
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < generar; ++i) {
            int best = 0;
            for (int j = 1; j < (int) lg.size(); ++j) if (lg[j] > lg[best]) best = j;
            sal.push_back(best);
            m.evaluar(st, &sal.back(), 1, lg, false);
        }
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("reparto: atención %.1f ms · FFN/MoE %.1f ms · salida %.1f ms (por token, %llu tokens medidos)\n",
                    m.rendimiento.ms_atencion / m.rendimiento.tokens, m.rendimiento.ms_ffn / m.rendimiento.tokens,
                    m.rendimiento.ms_salida / m.rendimiento.tokens, (unsigned long long) m.rendimiento.tokens);
        std::printf("generados %d tokens en %.2f s (%.2f tok/s):", generar, s, generar / s);
        for (size_t i = 4 + previo; i < sal.size(); ++i) std::printf(" %d", sal[i]);
        std::printf("\n");
        if (cocina) std::printf("%s\n", cocina->estadisticas().resumen().c_str());
        if (adiv) std::printf("%s\n", m.resumen_adivino().c_str());
        if (coc) std::printf("gráfica: %.1f envíos por token (%llu en total), %.0f ms esperando\n", (double) coc->est.envios / std::max(1, generar + 1),
                             (unsigned long long) coc->est.envios, coc->est.ms_esperando);
        return 0;
    }
    const int32_t toks[] = {1, 5, 9, 23, 77, 3, 64, 100};
    const int n = 8, V = m.hp().n_vocab;
    Estado st = m.nuevo_estado(64);
    std::vector<float> lg, todo;
    if (uno) {
        for (int i = 0; i < n; ++i) { m.evaluar(st, toks + i, 1, lg, false); todo.insert(todo.end(), lg.begin(), lg.end()); }
    } else {
        m.evaluar(st, toks, n, todo, true);
    }
    if (cocina) std::printf("%s\n", cocina->estadisticas().resumen().c_str());
    if (coc) std::printf("gráfica: %llu envíos, %llu tareas, %.0f ms\n", (unsigned long long) coc->est.envios, (unsigned long long) coc->est.tareas, coc->est.ms_esperando);
    std::printf("%s: %d tokens, vocab %d, logits[0][0..3] = %.5f %.5f %.5f %.5f\n", nombre_arq(m.hp().arq), n, V, todo[0], todo[1], todo[2], todo[3]);
    if (guardar) {  // los logits, para comparar dos ejecuciones
        FILE * g = std::fopen(guardar, "wb");
        if (g) { std::fwrite(todo.data(), 4, todo.size(), g); std::fclose(g); }
    }
    if (!ref) { m.usar_gpu(nullptr); return 0; }
    FILE * f = std::fopen(ref, "rb");
    if (!f) { std::perror(ref); return 1; }
    std::vector<float> r((size_t) n * V);
    if (std::fread(r.data(), 4, r.size(), f) != r.size()) { std::fprintf(stderr, "referencia corta\n"); return 1; }
    std::fclose(f);
    double maxd = 0, maxr = 0;
    int argmax_ok = 0;
    for (int t = 0; t < n; ++t) {
        int a = 0, b = 0;
        for (int j = 0; j < V; ++j) {
            const double d = std::fabs(todo[(size_t) t * V + j] - r[(size_t) t * V + j]);
            maxd = std::max(maxd, d);
            maxr = std::max(maxr, (double) std::fabs(r[(size_t) t * V + j]));
            if (todo[(size_t) t * V + j] > todo[(size_t) t * V + a]) a = j;
            if (r[(size_t) t * V + j] > r[(size_t) t * V + b]) b = j;
        }
        argmax_ok += a == b;
    }
    const bool ok = maxd <= 1e-3 * std::max(1.0, maxr);
    std::printf("  diferencia máxima %.3g (logits hasta %.3g), mismo token elegido %d/%d -> %s\n", maxd, maxr, argmax_ok, n, ok ? "IGUAL" : "DISTINTO");
    return ok ? 0 : 2;
}
