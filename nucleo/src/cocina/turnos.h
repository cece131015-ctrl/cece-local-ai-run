/* nucleo/src/cocina/turnos.h - 🔁 turnos de la gráfica y la RAM, token a token.
 *
 * En cada capa de cada token se decide quién calcula cada experto elegido por el enrutador:
 *   · si ya está en la VRAM, la gráfica;
 *   · si no, o se sube a la gráfica (echando a uno más frío) o lo calcula la CPU a la vez que la gráfica hace los suyos.
 *     Se elige lo que haga terminar antes a los dos (precios fijos: bus, VRAM y CPU), sin pasar de las subidas por
 *     token; los huecos libres se llenan siempre.  Así los expertos activos van turnándose entre la VRAM y la RAM según
 *     lo que pida cada token.
 * Y el adivino entra un poco: antes de llegar a la capa siguiente, los expertos que da por seguros se suben ya (unos
 * pocos por capa, y solo si echan a uno más frío), mientras la CPU calcula la atención.
 *
 * Todo con enteros y comparaciones exactas: la misma conversación da el mismo reparto cada vez (la gráfica y la CPU
 * suman los decimales en distinto orden, así que un reparto distinto podría cambiar el texto).
 *
 * Hay dos versiones iguales: la de Rust (nucleo/rust/turnos, la que se usa si se compiló con cargo) y la de C++
 * (turnos.cpp, la de respaldo).  nucleo-prueba --turnos comprueba que dan lo mismo.
 */
#ifndef CECE_TURNOS_H
#define CECE_TURNOS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int32_t e;          /* experto */
    int32_t hueco;      /* hueco de la VRAM donde está (-1: no está) */
    float calor;        /* cuánto se ha usado en esta sesión */
    uint64_t bytes;     /* lo que ocupa */
    int32_t forzado;    /* -1: lo hace la CPU · 0: normal · 1: a la gráfica aunque no quede presupuesto (leer el prompt) */
    int32_t sabe;       /* la gráfica sabe calcular su formato */
} CeceTurnoExperto;

typedef struct {
    int32_t capa;       /* -1: libre */
    int32_t e;
    float calor;        /* el del experto que tiene */
    uint64_t uso;       /* cuándo se usó por última vez (para desempatar: el más antiguo sale antes) */
    int32_t bloqueado;  /* no se puede echar (se usa en esta capa, o ya lo eligió esta misma llamada) */
} CeceTurnoHueco;

typedef struct {
    uint64_t bus_bytes_ms;  /* RAM → VRAM */
    uint64_t gpu_bytes_ms;  /* la gráfica leyendo sus pesos */
    uint64_t cpu_bytes_ms;  /* la CPU leyendo los suyos */
    int32_t max_subidas;    /* subidas que quedan en este token (echando a otro; los huecos libres no cuentan) */
} CeceTurnoPrecios;

typedef struct {
    int32_t hueco;  /* -1: la CPU */
    int32_t subir;  /* hay que copiarlo a ese hueco */
} CeceTurnoAsignacion;

/* Reparte los expertos de una capa.  `huecos` se actualiza: los elegidos quedan con su nuevo experto y bloqueados.
 * Devuelve las subidas que echan a otro (o -1 si n pasa de 4096). */
int32_t cece_turnos_repartir(const CeceTurnoExperto * exps, size_t n, CeceTurnoHueco * huecos, size_t nh, int32_t capa,
                             const CeceTurnoPrecios * precios, CeceTurnoAsignacion * salida);

/* El adivino: `pred` en orden de confianza (el primero, el más seguro).  Elige hueco para como mucho `max` de los que
 * no están en la VRAM (libre, o uno más frío que no esté bloqueado); salida[i] = hueco o -1.  Devuelve cuántos. */
int32_t cece_turnos_adelantar(const CeceTurnoExperto * pred, size_t n, CeceTurnoHueco * huecos, size_t nh, int32_t capa,
                              int32_t max, int32_t * salida);

/* La versión de C++ (siempre está): la de respaldo y la que compara nucleo-prueba. */
int32_t cece_turnos_repartir_cpp(const CeceTurnoExperto * exps, size_t n, CeceTurnoHueco * huecos, size_t nh, int32_t capa,
                                 const CeceTurnoPrecios * precios, CeceTurnoAsignacion * salida);
int32_t cece_turnos_adelantar_cpp(const CeceTurnoExperto * pred, size_t n, CeceTurnoHueco * huecos, size_t nh, int32_t capa,
                                  int32_t max, int32_t * salida);
const char * cece_turnos_motor(void);  /* "Rust" o "C++": cuál se usa */

#ifdef __cplusplus
}
#endif

#endif
