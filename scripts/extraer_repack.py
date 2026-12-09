# Uso: python3 scripts/extraer_repack.py <llama.cpp>/ggml/src/ggml-cpu nucleo/src/quant/ggml
# Copia de ggml-cpu (MIT) los núcleos "repack" de x86 que usa el núcleo de cece para leer el prompt.
import re, sys
L = sys.argv[1]  # .../ggml/src/ggml-cpu
dst = sys.argv[2]
x86 = open(L + '/arch/x86/repack.cpp').read().split('\n')
gen = open(L + '/repack.cpp').read()
hdr = open(L + '/repack.h').read()

def funcion(src, firma):
    i = src.index(firma)
    j = src.index('{', i)
    prof = 0
    for k in range(j, len(src)):
        if src[k] == '{': prof += 1
        elif src[k] == '}':
            prof -= 1
            if prof == 0: return src[i:k + 1]
    raise SystemExit('sin fin: ' + firma)

def linea(pat, desde=0):
    for n in range(desde, len(x86)):
        if x86[n].startswith(pat): return n
    raise SystemExit('no está: ' + pat)

a = linea('#if defined(__GNUC__)')
b = linea('void ggml_gemv_q2_K_8x8_q8_K(')
c = linea('void ggml_gemm_q4_0_8x8_q8_0(')
d = linea('void ggml_gemm_q2_K_8x8_q8_K(')
cuerpo = '\n'.join(x86[a:b]) + '\n' + '\n'.join(x86[c:d])

# estructuras de repack.h que hacen falta
estr = []
estr.append(hdr[hdr.index('template <int K> constexpr int QK_0()'):hdr.index('// control size')])
for s in ['struct block_q4_Kx8 {', 'struct block_q8_Kx4 {', 'struct block_iq4_nlx8 {', 'struct block_mxfp4x8 {']:
    estr.append(funcion(hdr, s) + ';')
estr.append('using block_q4_0x8 = block<4, 8>;\nusing block_q8_0x4 = block<8, 4>;')

# reordenadores (repack.cpp, genéricos)
reord = []
for s in ['static block_q4_0x8 make_block_q4_0x8(', 'static block_q4_Kx8 make_block_q4_Kx8(',
          'static block_iq4_nlx8 make_block_iq4_nlx8(', 'static block_mxfp4x8 make_block_mxfp4x8(']:
    reord.append(funcion(gen, s))

nombres = ['ggml_quantize_mat_q8_0_4x8', 'ggml_quantize_mat_q8_K_4x8', 'ggml_gemv_q4_0_8x8_q8_0', 'ggml_gemv_q4_K_8x8_q8_K',
           'ggml_gemv_iq4_nl_8x8_q8_0', 'ggml_gemv_mxfp4_8x8_q8_0', 'ggml_gemm_q4_0_8x8_q8_0', 'ggml_gemm_q4_K_8x8_q8_K',
           'ggml_gemm_iq4_nl_8x8_q8_0', 'ggml_gemm_mxfp4_8x8_q8_0']
inalc = sorted(set(re.findall(r'\b(ggml_\w+_generic|ggml_gemm_iq4_nl_4x4_q8_0)\s*\(', cuerpo)))

out = []
out.append('''// repack_x86.cpp - COPIA de ggml-cpu (llama.cpp, licencia MIT, ver AVISOS.md): los núcleos "repack" de x86 (AVX2)
// que multiplican 8 filas de pesos por 4 tokens a la vez.  Se compila solo con -mavx2 -mfma -mf16c y se usa solo si la
// CPU tiene AVX2.  Los nombres llevan el prefijo cece_ para no chocar con la ggml de llama.cpp (la app carga las dos).
// Generado por scripts/extraer_repack.py desde ggml-cpu/arch/x86/repack.cpp y ggml-cpu/repack.{h,cpp}.
#include "renombre_cece.h"  // tablas de ggml con nombre propio
// Los GGML_ASSERT llaman a ggml_abort: con MSVC queda la referencia y, sin la ggml de llama.cpp al lado (las
// herramientas de prueba del núcleo), no enlazaría.  Este archivo usa la suya.
#define ggml_abort cece_repack_abortar
#define GGML_COMMON_IMPL_CPP
#define GGML_COMMON_DECL_CPP
#include "ggml-common.h"
#include "ggml-impl.h"
#include "ggml-cpu-impl.h"
#include "simd-mappings.h"
#define CECE_REPACK_ESTRUCTURAS
#include "repack_cece.h"

#include <cmath>
#include <cstring>
#include <cassert>
#include <cstdlib>
#include <cstdio>

extern "C" void ggml_abort(const char * file, int line, const char *, ...) {
    std::fprintf(stderr, "cece (repack): fallo en %s:%d\\n", file, line);
    std::abort();
}

#define UNUSED GGML_UNUSED
''')
for n in inalc:
    out.append('#define %s(...) std::abort()  // no se llega: este archivo siempre tiene AVX2' % n)
out.append('')
out.append('// (las funciones públicas toman el enlace C de sus declaraciones en repack_cece.h)')
out.append(cuerpo)
out.append('// ---- reordenar pesos (repack.cpp, genérico)')
out.extend(reord)
out.append('''
extern "C" {
// Reordena 8 filas seguidas (cada una de `bloques` bloques del formato) al formato intercalado de 8 filas.
void cece_reordenar_q4_K_8(const void * filas, size_t bytes_fila, int bloques, void * dst) {
    block_q4_K t[8];
    block_q4_Kx8 * o = (block_q4_Kx8 *) dst;
    for (int b = 0; b < bloques; ++b) {
        for (int i = 0; i < 8; ++i) t[i] = ((const block_q4_K *) ((const char *) filas + i * bytes_fila))[b];
        o[b] = make_block_q4_Kx8(t, 8);
    }
}
void cece_reordenar_q4_0_8(const void * filas, size_t bytes_fila, int bloques, void * dst) {
    block_q4_0 t[8];
    block_q4_0x8 * o = (block_q4_0x8 *) dst;
    for (int b = 0; b < bloques; ++b) {
        for (int i = 0; i < 8; ++i) t[i] = ((const block_q4_0 *) ((const char *) filas + i * bytes_fila))[b];
        o[b] = make_block_q4_0x8(t, 8);
    }
}
void cece_reordenar_iq4_nl_8(const void * filas, size_t bytes_fila, int bloques, void * dst) {
    block_iq4_nl t[8];
    block_iq4_nlx8 * o = (block_iq4_nlx8 *) dst;
    for (int b = 0; b < bloques; ++b) {
        for (int i = 0; i < 8; ++i) t[i] = ((const block_iq4_nl *) ((const char *) filas + i * bytes_fila))[b];
        o[b] = make_block_iq4_nlx8(t, 8);
    }
}
void cece_reordenar_mxfp4_8(const void * filas, size_t bytes_fila, int bloques, void * dst) {
    block_mxfp4 t[8];
    block_mxfp4x8 * o = (block_mxfp4x8 *) dst;
    for (int b = 0; b < bloques; ++b) {
        for (int i = 0; i < 8; ++i) t[i] = ((const block_mxfp4 *) ((const char *) filas + i * bytes_fila))[b];
        o[b] = make_block_mxfp4x8(t, 8);
    }
}
}  // extern "C"
''')
open(dst + '/repack_x86.cpp', 'w').write('\n'.join(out))

h = ['''// repack_cece.h - estructuras intercaladas de ggml-cpu/repack.h (llama.cpp, MIT) y la interfaz de los núcleos
// copiados en repack_x86.cpp.  Los nombres de ggml se cambian por cece_* para no chocar con llama.cpp.
#pragma once
#include <stddef.h>
#include <stdint.h>
''']
for n in nombres:
    h.append('#define %s cece_%s' % (n, n))
h.append('''
#if defined(__cplusplus) && defined(CECE_REPACK_ESTRUCTURAS)  // necesitan ggml-common.h
''')
h.append('\n'.join(estr))
h.append('''#endif

#ifdef __cplusplus
extern "C" {
#endif
void ggml_quantize_mat_q8_0_4x8(const float * x, void * vy, int64_t k);
void ggml_quantize_mat_q8_K_4x8(const float * x, void * vy, int64_t k);''')
for n in nombres[2:]:
    h.append('void %s(int n, float * s, size_t bs, const void * vx, const void * vy, int nr, int nc);' % n)
h.append('''void cece_reordenar_q4_K_8(const void * filas, size_t bytes_fila, int bloques, void * dst);
void cece_reordenar_q4_0_8(const void * filas, size_t bytes_fila, int bloques, void * dst);
void cece_reordenar_iq4_nl_8(const void * filas, size_t bytes_fila, int bloques, void * dst);
void cece_reordenar_mxfp4_8(const void * filas, size_t bytes_fila, int bloques, void * dst);
#ifdef __cplusplus
}
#endif''')
open(dst + '/repack_cece.h', 'w').write('\n'.join(h) + '\n')
print('ok', len(cuerpo.split('\n')), 'líneas; inalcanzables:', inalc)
