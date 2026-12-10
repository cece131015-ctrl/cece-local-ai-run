// avx512/quants_x86.c - los vec_dot de ggml (arch/x86/quants.c) compilados otra vez con AVX-512 (avx512f/bw/dq/vl +
// VNNI).  Con CECE_COPIA_AVX512, renombre_cece.h les pone el prefijo cece_avx512_; se eligen al arrancar si la CPU
// lo tiene (vecdot.cpp).
#include "../arch/x86/quants.c"
