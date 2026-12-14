/* cece_ik.h - 🔀 lector ik_llama.cpp: lee el prompt con ik_llama.cpp y pasa su memoria K/V al motor propio.
 *
 * ik_llama.cpp (https://github.com/ikawrakow/ik_llama.cpp) es otra versión de llama.cpp con núcleos de CPU más rápidos
 * para leer muchos tokens a la vez.  Tiene sus propios ggml y llama con los mismos nombres que llama.cpp, así que va
 * en una biblioteca aparte (cece_ik.dll / libcece_ik.so / libcece_ik.dylib) con todo escondido menos estas funciones:
 * el programa la abre al arrancar si está, y si no está sigue con llama.cpp.
 *
 * Solo C, para que valga con cualquier compilador.  Todas devuelven 0 si fue bien.
 */
#ifndef CECE_IK_H
#define CECE_IK_H

#include <stdint.h>

#if defined(_WIN32)
#  if defined(CECE_IK_CONSTRUYENDO)
#    define CECE_IK_API __declspec(dllexport)
#  else
#    define CECE_IK_API __declspec(dllimport)
#  endif
#else
#  define CECE_IK_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define CECE_IK_VERSION_API 3

/* opciones de cece_ik_abrir */
#define CECE_IK_REORDENAR 1  /* copia de los pesos reordenada para sus núcleos (lee ~10 % más rápido; ocupa el modelo en RAM) */

typedef struct cece_ik cece_ik;

CECE_IK_API int cece_ik_version_api(void);
CECE_IK_API const char * cece_ik_commit(void);   /* commit de ik_llama.cpp con que se compiló */

/* Abre el modelo (ruta UTF-8) en la CPU, con la caché K/V en F16 y atención flash.  NULL si no pudo (err dice por qué).
 * `opciones`: CECE_IK_REORDENAR o 0. */
CECE_IK_API cece_ik * cece_ik_abrir(const char * ruta, int n_ctx, int hilos, int lote, int opciones, char * err, int n_err);
CECE_IK_API void cece_ik_cerrar(cece_ik * ik);

/* Lee prompt[0, hasta) (lo que ya tenía en su caché no lo vuelve a leer) y prepara la caché de [desde, hasta) para
 * cece_ik_copiar.  *leidos = tokens calculados.  `parar` (puede ser NULL): si pasa a distinto de 0, deja de leer. */
CECE_IK_API int cece_ik_leer(cece_ik * ik, const int32_t * prompt, int desde, int hasta, const volatile int * parar, int * leidos);


/* Copia la caché de las posiciones [desde, hasta) de la última lectura a la del motor propio (float): k[il] y v[il]
 * tienen dk[il] y dv[il] números por posición (la posición p empieza en p * dk[il]; 0 = la capa no tiene, como V en
 * MLA o K/V en las capas recurrentes).  En los modelos con capas recurrentes copia también su estado del final:
 * conv[il] (nconv[il] números: la ventana de `ventana` pasos, [paso][canal]) y ssm[il] (nssm[il]: matrices de hv × hv
 * por cabeza, [v][k]). */
CECE_IK_API int cece_ik_copiar(cece_ik * ik, int desde, int hasta, int n_capas, float * const * k, const int64_t * dk,
                               float * const * v, const int64_t * dv, float * const * conv, const int64_t * nconv,
                               float * const * ssm, const int64_t * nssm, int ventana, int hv);

/* Lo contrario: le pone la caché del motor propio de [0, hasta) (y su estado recurrente en esa posición) para no tener
 * que volver a leer esos tokens.  Necesita una lectura antes (para saber el formato). */
CECE_IK_API int cece_ik_poner(cece_ik * ik, const int32_t * prompt, int hasta, int n_capas, const float * const * k,
                              const int64_t * dk, const float * const * v, const int64_t * dv, const float * const * conv,
                              const int64_t * nconv, const float * const * ssm, const int64_t * nssm, int ventana, int hv);

CECE_IK_API int cece_ik_recurrente(const cece_ik * ik);        /* 1: el modelo tiene capas recurrentes */
CECE_IK_API void cece_ik_olvidar(cece_ik * ik);               /* vacía su caché */
CECE_IK_API int cece_ik_en_cache(const cece_ik * ik);          /* tokens que tiene leídos */
CECE_IK_API const char * cece_ik_motivo(const cece_ik * ik);   /* por qué falló lo último */

#ifdef __cplusplus
}
#endif

#endif
