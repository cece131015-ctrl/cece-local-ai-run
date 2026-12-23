// nucleo/src/modelos/modelo.hpp - el modelo del motor propio: lee los pesos del GGUF y calcula los logits.
//
// Arquitecturas (primera entrega):
//   qwen2, qwen3            - Qwen2 / 2.5 / 3 normales
//   qwen3moe                - Qwen3 MoE (30B-A3B, 235B-A22B, Qwen3-Coder...)
//   qwen35, qwen35moe       - Qwen3.5 / 3.6 / 3.8 (atención con puerta + Gated DeltaNet, MoE con experto compartido)
//   deepseek2               - DeepSeek V2/V3/V3.1/R1 y Kimi K2.x (MLA + MoE con sesgo de selección y grupos)
//   llama                   - Llama 1/2/3.x, Mistral, Mixtral (MoE), y la mayoría de sus derivados
//   mistral3                - Mistral Small/Large 3, Ministral 3 (llama + temperatura de atención y YaRN)
//   qwen3next               - Qwen3-Next (DeltaNet con cabezas intercaladas, beta/alfa juntas)
//
// Los expertos no se leen directamente: se piden a una FuenteExpertos (la cocina), que decide si vienen del SSD,
// de la RAM o de la gráfica.
#pragma once

#include "../core/gguf.hpp"
#include "../kernels/cpu/ops.hpp"

#include <memory>
#include <mutex>
#include <string>
#include <stdexcept>
#include <vector>

namespace cece::nucleo {

enum class Arq { Qwen2, Qwen3, Qwen3Moe, Qwen35, Qwen35Moe, DeepSeek2, Llama, Mistral3, Qwen3Next };
const char * nombre_arq(Arq a);
bool arq_soportada(const std::string & arch, Arq * a = nullptr);

enum class Puerta { Softmax = 1, Sigmoide = 2, SoftmaxPeso = 3, RaizSoftplus = 4 };

// Las matrices de un experto (una sola matriz cada una, ya recortada al experto).
struct VistaExperto {
    Peso gate, up, down, gate_up;  // gate_up: la versión fusionada (primero gate, luego up)
};

class FuenteExpertos {
  public:
    virtual ~FuenteExpertos() = default;
    // Devuelve las matrices del experto `e` de la capa `capa`.  Válidas hasta soltar().
    virtual VistaExperto pedir(int capa, int e) = 0;
    virtual void soltar(int capa, int e) { (void) capa; (void) e; }
    // Aviso del adivino: probablemente se usarán estos expertos de esta capa (puede ignorarse).
    // `lejania`: 1 = la capa siguiente, 2 = la de después (menos prioridad).
    virtual void anticipar(int capa, const std::vector<int> & expertos, int lejania = 1) { (void) capa; (void) expertos; (void) lejania; }
    // Empieza un paso nuevo (un token o un lote): para los presupuestos por token.
    virtual void nuevo_paso() {}
    // Lo que de verdad eligió el enrutador (para medir los aciertos del adivino y pedir ya los que falten).
    virtual void elegidos(int capa, const std::vector<int> & expertos) { (void) capa; (void) expertos; }
    // ¿Se puede usar ya sin esperar?
    virtual bool listo(int capa, int e) { (void) capa; (void) e; return true; }
    // Pone el experto también en la gráfica (si hay cocinero y sitio) y lo apunta en `v`.  false: se hace en la CPU.
    // Si hay que subirlo, la copia queda pendiente: tomar_subidas() se la da al hilo de la gráfica, que la hace en el
    // mismo envío que el cálculo; así la CPU calcula sus expertos a la vez en vez de esperar al bus.
    virtual bool en_gpu(int capa, int e, VistaExperto & v) { (void) capa; (void) e; (void) v; return false; }
    virtual std::vector<SubidaGpu> tomar_subidas() { return {}; }
    // Decide de una vez, en orden de experto, cuáles de estos calcula la gráfica (en_gpu lo cumple después).
    virtual void decidir_gpu(int capa, const std::vector<int> & exps) { (void) capa; (void) exps; }
    // 🔮 El adivino entra un poco en los turnos: `pred`, los que da por seguros para esa capa (el primero, el más
    // seguro).  La fuente puede subir unos pocos a la gráfica ya, mientras la CPU calcula la atención.
    virtual void adelantar_gpu(int capa, const std::vector<int> & pred) { (void) capa; (void) pred; }
    // Leer el prompt: `filas[i]` tokens van al experto exps[i] de esta capa.  La fuente puede decidir qué
    // expertos que no están en la VRAM se suben a la gráfica y cuáles calcula la CPU.  `hilos`: los de la CPU.
    virtual void plan_prompt(int capa, const std::vector<int> & exps, const std::vector<int> & filas, int hilos) {
        (void) capa; (void) exps; (void) filas; (void) hilos;
    }
};

struct Hparams {
    Arq arq = Arq::Qwen2;
    int n_embd = 0, n_capas = 0, n_vocab = 0, n_ctx_entreno = 0;
    std::vector<int> n_cabezas, n_cabezas_kv, n_ff, n_exp_usados;
    int hd_k = 0, hd_v = 0, n_rot = 0;
    float eps = 1e-6f;
    // RoPE
    float rope_base = 10000.0f, rope_escala = 1.0f, yarn_ext = 0.0f, yarn_atencion = 1.0f, yarn_rapido = 32.0f,
          yarn_lento = 1.0f, yarn_log_mul = 0.0f;
    int ctx_original = 0;
    int secciones[4] = {0, 0, 0, 0};
    float escala_atencion = 0.0f;  // 0 = 1/sqrt(hd)
    float temp_atencion = 0.0f;    // Mistral3/Llama4: Q *= log(floor(pos / suelo) + 1) * temp + 1
    int temp_suelo = 0;
    std::vector<float> rope_factores;  // rope_freqs (Llama 3.1+)
    // MoE
    int n_expertos = 0, n_ff_exp = 0, n_ff_compartido = 0, n_compartidos = 0, n_grupos = 0, n_grupos_usados = 0;
    int capas_densas_inicio = 0;
    Puerta puerta = Puerta::Softmax;
    bool normalizar_pesos = false;
    float escala_pesos = 0.0f;
    // MLA (DeepSeek/Kimi)
    int q_lora = 0, kv_lora = 0, hd_k_mla = 0, hd_v_mla = 0;
    // Gated DeltaNet (Qwen3.5)
    std::vector<bool> recurrente;
    int ssm_conv = 0, ssm_interno = 0, ssm_estado = 0, ssm_grupos = 0, ssm_dt_rango = 0;
    bool gdn_intercalado = false;  // Qwen3-Next: la cabeza v h usa la q/k h / (nv/nk) (no h % nk)
};

struct Capa {
    bool recurrente = false, moe = false, mla = false;
    std::vector<float> attn_norm, ffn_norm, q_norm, k_norm;
    // atención normal / con puerta
    Peso wq, wk, wv, wqkv, wo;
    std::vector<float> bq, bk, bv, bqkv, bo;
    // MLA
    Peso wq_a, wq_b, wkv_a, wk_b, wv_b, wkv_b;
    std::vector<float> q_a_norm, kv_a_norm;
    // Gated DeltaNet
    Peso ssm_z, ssm_beta, ssm_alpha, ssm_out, ssm_in, ssm_ba;  // ssm_in/ssm_ba: formato de Qwen3-Next
    std::vector<float> ssm_dt_b, ssm_a, ssm_norm, conv1d;
    // FFN densa
    Peso ffn_gate, ffn_up, ffn_down;
    std::vector<float> ffn_gate_b, ffn_up_b, ffn_down_b;
    // MoE
    Peso router;
    std::vector<float> router_b, sesgo_seleccion;
    Peso gate_exps, up_exps, down_exps, gate_up_exps;  // tensores 3D completos (para la despensa)
    Peso gate_sh, up_sh, down_sh, puerta_sh;
    int n_usados = 0;
};

// Estado de una conversación: caché de atención y estados recurrentes.
struct Estado {
    int n_ctx = 0, n_pos = 0;
    // 🧠 Memoria K/V dinámica: k y v tienen sitio para `cap` tokens y crecen al usarse (de 256 en 256 al principio,
    // luego un 50 % cada vez), hasta n_ctx.  Una conversación corta ocupa poco aunque el contexto sea grande.
    int cap = 0;
    std::vector<std::vector<float>> k, v;          // por capa: [cap][dk] y [cap][dv]
    std::vector<int64_t> dk, dv;                   // floats por token de cada capa (0: la capa no guarda K/V)
    std::vector<std::vector<float>> conv, ssm;     // por capa recurrente
    // ⚡ Para volver atrás en las capas recurrentes tras comprobar un borrador de la escritura especulativa: con
    // `activo`, cada capa recurrente apunta su estado de antes del lote y lo que usó con cada token (ver volver_atras).
    struct Deshacer {
        bool activo = false;
        int n = 0;  // tokens del último lote apuntado
        std::vector<std::vector<float>> ssm0, ventana, conv, beta, alfa;  // por capa
    } deshacer;
    // Que quepan `tokens` posiciones (crece si hace falta; nunca pasa de n_ctx).
    void reservar(int tokens) {
        if (tokens <= cap) return;
        if (tokens > n_ctx) throw std::runtime_error("it doesn't fit in the context");
        int nueva = std::max(tokens, cap + std::max(256, cap / 2));
        nueva = std::min(n_ctx, (nueva + 255) / 256 * 256);
        for (size_t il = 0; il < k.size(); ++il) {
            if (dk[il]) k[il].resize((size_t) nueva * (size_t) dk[il]);
            if (dv[il]) v[il].resize((size_t) nueva * (size_t) dv[il]);
        }
        cap = nueva;
    }
    uint64_t bytes_kv() const {
        uint64_t b = 0;
        for (size_t il = 0; il < k.size(); ++il) b += (k[il].capacity() + v[il].capacity()) * sizeof(float);
        return b;
    }
};

struct Rendimiento {
    double ms_atencion = 0, ms_ffn = 0, ms_salida = 0;
    uint64_t tokens = 0;
};

class Cocinero;

class Modelo {
  public:
    Modelo(const fs::path & ruta, int hilos = 0);
    ~Modelo();

    const Hparams & hp() const { return hp_; }
    // Deja las capas recurrentes como estaban tras los primeros `quedan` tokens del último lote apuntado (Estado::
    // deshacer): el estado de antes del lote y esos tokens otra vez, con las mismas cuentas (sale idéntico bit a bit).
    void volver_atras(Estado & st, int quedan);
    Gguf & gguf() { return *g_; }
    const Capa & capa(int i) const { return capas_[i]; }
    Hilos & hilos() { return hilos_; }

    // Fuente de expertos (por defecto: lectura directa del archivo mapeado).
    void usar_fuente(FuenteExpertos * f) { fuente_ = f ? f : directa_.get(); }
    // Adivino: al llegar al MoE de una capa, prueba el enrutador de la siguiente sobre el mismo estado y avisa.
    // `extra`: cuántos expertos de más adivina por token (más aciertos a cambio de más lecturas).
    void usar_adivino(bool si, int extra = 0) { adivino_ = si; adivino_extra_ = extra; }
    bool adivino() const { return adivino_; }
    // En el mismo hilo (para pruebas y para comparar); por defecto va en su propio hilo.
    void adivino_sincrono(bool si) { adivino_sincrono_ = si; }
    // Cobertura de cada adivinanza (temprana, afinada y las dos juntas) y cuánto pesa cada pista aprendida.
    std::string resumen_adivino();

    // Sube a la gráfica los pesos densos que quepan (deja `reserva` bytes para los expertos).  Devuelve los bytes subidos.
    uint64_t usar_gpu(Cocinero * c, uint64_t reserva = 0);
    // Varias gráficas: las capas se reparten según la VRAM de cada una; la primera guarda además `reserva` bytes
    // para los expertos.
    uint64_t usar_gpus(const std::vector<Cocinero *> & cs, uint64_t reserva = 0);
    Cocinero * gpu() const { return gpu_; }

    Estado nuevo_estado(int n_ctx) const;
    // Evalúa `n` tokens desde la posición st.n_pos.  Escribe los logits de todos (o solo del último) en `logits`.
    void evaluar(Estado & st, const int32_t * tokens, int n, std::vector<float> & logits, bool todos = false);
    // 🚦 Lote continuo: un token de cada conversación (cada una con su Estado), todos en una pasada.  Las proyecciones,
    // los expertos y la salida se calculan para todas las filas a la vez (los pesos se leen una vez); la atención, cada
    // fila con su propia memoria K/V.  `logits`: una fila de n_vocab por conversación.  (El adivino no se usa aquí.)
    void evaluar_lote(const std::vector<Estado *> & sts, const int32_t * tokens, std::vector<float> & logits);
    // Bytes de memoria K/V (y estado recurrente) por token de contexto (para saber cuántas conversaciones caben).
    uint64_t bytes_kv_por_token() const;

    // ⚡ Borrador propio (escritura especulativa sin modelo extra): el mismo modelo, con menos expertos por capa y solo
    // las filas `candidatos` de la salida, propone el token que viene después de `token`.  Es aproximado a propósito:
    // lo que proponga se comprueba después con el modelo entero de una vez, así que el texto no cambia.  Escribe la
    // caché en la posición st.n_pos (la comprobación la sobrescribe) y no mueve st.n_pos.  `prob`: lo seguro que está
    // (su probabilidad entre los candidatos).  Solo MoE sin capas recurrentes (sabe_borrador()).
    bool sabe_borrador() const;
    int expertos_borrador() const;
    int32_t borrador(Estado & st, int32_t token, const std::vector<int32_t> & candidatos, float * prob = nullptr);

    Rendimiento rendimiento;

  private:
    std::unique_ptr<Gguf> g_;
    Hparams hp_;
    std::vector<Capa> capas_;
    Peso tok_embd_, salida_;
    std::vector<float> norm_salida_, sesgo_salida_;
    Hilos hilos_;
    std::unique_ptr<FuenteExpertos> directa_;
    FuenteExpertos * fuente_ = nullptr;
    bool adivino_ = false, adivino_sincrono_ = false;
    // Mientras calcula un borrador: menos expertos, solo las filas de `cand_borr_` y sin tocar al adivino.
    bool en_borrador_ = false;
    bool en_lote_ = false;  // evaluar_lote: varias conversaciones (sin adivino)
    int k_borrador_ = 0;
    const std::vector<int32_t> * cand_borr_ = nullptr;
    Cocinero * gpu_ = nullptr;
    int adivino_extra_ = 0;
    // 👨‍🍳 Hilo fijo de la gráfica: sube y calcula sus expertos mientras la CPU calcula los suyos (antes se creaba un
    // hilo por capa y token: eso cuesta decenas de microsegundos cada vez).
    class Trabajador;
    std::unique_ptr<Trabajador> trab_gpu_;

    void leer_hparams();
    void leer_pesos();
    Peso peso(const std::string & nombre, bool obligatorio = true);
    std::vector<float> vector(const std::string & nombre, bool obligatorio = true);
    Rope rope_capa(int il) const;

    void atencion_normal(int il, Estado & st, const float * h, int n, float * sal, const std::vector<Estado *> * filas = nullptr);
    void atencion_mla(int il, Estado & st, const float * h, int n, float * sal);
    void deltanet(int il, Estado & st, const float * h, int n, float * sal);
    void paso_delta(float * M, const float * f, int t, int hh, int kh, const float * beta, const float * alfa, float * delta) const;
    void ffn_densa(const Peso & g, const Peso & u, const Peso & d, const float * h, int n, float * sal,
                   const std::vector<float> * bg = nullptr, const std::vector<float> * bu = nullptr,
                   const std::vector<float> * bd = nullptr);
    void moe(int il, const float * h, int n, float * sal, const float * residuo);
    using PorExperto = std::vector<std::vector<std::pair<int, float>>>;  // por experto: (token, peso)
    // Huecos: cada (experto, token) deja su salida sin pesar en su hueco; se suman después en orden fijo.
    struct Huecos {
        std::vector<std::vector<int>> fila;  // por experto: hueco de cada uno de sus tokens (token·k + puesto)
        std::vector<float> y, w;              // [hueco][E] salidas y su peso
        bool activos() const { return !w.empty(); }
    };
    void moe_cpu_lote(const PorExperto & por_exp, const std::vector<int> & tanda, const std::vector<VistaExperto> & ve,
                      const std::vector<int64_t> & F, const std::vector<int64_t> & off_act, const float * hn, float * sal,
                      Huecos * hu = nullptr);
    void adivinar(int il, const float * residuo, const float * compartido, int n, Hilos & h);
    // 🔮 El adivino trabaja en su propio hilo (de la cocina): recibe el último trabajo por un buzón que
    // nunca bloquea y siempre se queda con el más nuevo (LatestLookaheadMailbox).
    struct TrabajoAdivino {
        int il = -1, n = 0;
        std::vector<float> residuo, compartido;
    };
    struct HiloAdivino;
    std::unique_ptr<HiloAdivino> hilo_adivino_;
    void encargar_adivino(int il, const float * residuo, const float * compartido, int n);
    void enrutar(int il, const float * h, int n, std::vector<int> & sel, std::vector<float> & pesos, int k = -1,
                 Hilos * hilos = nullptr, std::vector<float> * puntos = nullptr);

    // 🔮 Pistas del adivino, además del enrutador de la capa siguiente: los expertos que eligió el token anterior y
    // los más usados últimamente.  Cuánto pesa cada pista lo aprende solo, token a token (perceptrón por parejas:
    // cada experto elegido que no se adivinó contra cada adivinado que sobró).
    // Dos adivinanzas por capa: temprana (L+1 desde la capa anterior, antes de sus expertos) y afinada (L+1 con la capa
    // anterior ya entera).  La temprana da más tiempo pero se equivoca más: solo pide los expertos de los que está
    // segura (a más de medio error típico por encima del K-ésimo).  La afinada pide los K y los dudosos (a menos de
    // `margen` errores típicos por debajo), y el margen se ajusta para no dejar fuera más de 1 de cada 2000 elegidos.
    // El error típico de cada una se mide por capa al enrutar de verdad.
    enum TipoAdivino { kTemprano = 0, kAfinado = 1, kTiposAdivino = 2 };
    struct PistasAdivino {
        std::mutex mu;
        uint64_t paso = 0;
        // [capa] lo que suma su atención, en media móvil (mitad el token, mitad lo de antes), hasta cada token del
        // último lote, que empezaba en la posición delta_pos.  Para adivinar el token de la posición p se usa la fila
        // p-1 (tras comprobar borradores, la del último aceptado).  La media acierta más que el último token solo.
        std::vector<std::vector<float>> delta_atencion;
        std::vector<int64_t> delta_pos, delta_n;  // [capa]
        int64_t pos = 0;  // posición del primer token del lote que se está evaluando
        std::vector<std::vector<int>> pred[kTiposAdivino];        // [tipo][capa] lo adivinado en este paso
        std::vector<std::vector<float>> puntos[kTiposAdivino];    // [tipo][capa] sus puntuaciones (escala de comparar)
        std::vector<uint64_t> paso_pred[kTiposAdivino];           // [tipo][capa] paso en que se adivinó
        std::vector<float> var[kTiposAdivino];                    // [tipo][capa] varianza del error de las puntuaciones
        std::vector<float> margen;  // [capa] de la afinada: se empieza holgado (2) y se ajusta en cada capa
        // Cuánto se equivocó la afinada con este token en la última capa medida, frente a lo normal en esa capa: si
        // este token se sale de lo habitual, la capa siguiente se adivina con más margen (los fallos van juntos).
        float rel = 1.0f;
        uint64_t elegidos = 0, medidas = 0, en[kTiposAdivino] = {}, n_pred[kTiposAdivino] = {}, en_union = 0, n_union = 0;
    } pistas_;
    // K = expertos por token (los del modelo + los fijos de más).  Para varios tokens, la unión.  Con n == 1 apunta la
    // adivinanza en las pistas (para medirla y aprender).
    void elegir_adivinados(int objetivo, const float * xn, int n, int K, std::vector<int> & pred, Hilos & hh, TipoAdivino tipo, std::vector<int> * seguros = nullptr);
    void afinar_adivino(int objetivo, const float * x, int n);
    void aprender_adivino(int il, const int * sel, int k, int n, const float * puntos_verdad);
    // La atención de `capa` en el token anterior al lote que se evalúa (vacío si no se sabe).
    std::vector<float> delta_previo(int capa);
};

}  // namespace cece::nucleo
