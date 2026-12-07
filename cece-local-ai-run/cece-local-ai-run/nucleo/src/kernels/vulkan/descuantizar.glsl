// descuantizar.glsl - formatos de los pesos (los de GGUF) para los shaders del cocinero: trozo(f, t, v) deja en v los
// 32 valores del trozo t de la fila que empieza en el byte f.  Fórmulas de ggml (ggml-quants.c, MIT).
// Antes de incluirlo: el búfer `w` (uint) y TIPO.

uint byte_en(uint b) { return (w[b >> 2] >> ((b & 3u) * 8u)) & 0xFFu; }
int sbyte_en(uint b) { int v = int(byte_en(b)); return v >= 128 ? v - 256 : v; }
float f16_en(uint b) {  // b par
    const uint v = (w[b >> 2] >> ((b & 2u) * 8u)) & 0xFFFFu;
    return unpackHalf2x16(v).x;
}

#if TIPO == 20 || TIPO == 23
const float kIQ4NL[16] = float[16](-127., -104., -83., -65., -49., -35., -22., -10., 1., 13., 25., 38., 53., 69., 89., 113.);
#endif
#if TIPO == 39
const float kMXFP4[16] = float[16](0., 1., 2., 3., 4., 6., 8., 12., 0., -1., -2., -3., -4., -6., -8., -12.);
#endif
uint u32_en(uint b) {  // 4 bytes desde b (alineado a 2)
    return (b & 3u) == 0u ? w[b >> 2] : (w[b >> 2] >> 16) | (w[(b >> 2) + 1u] << 16);
}

#if TIPO == 12 || TIPO == 13
// get_scale_min_k4 de ggml
void escala_min(uint j, uint s, out float sc, out float mn) {
    if (j < 4u) {
        sc = float(byte_en(s + j) & 63u);
        mn = float(byte_en(s + j + 4u) & 63u);
    } else {
        sc = float((byte_en(s + j + 4u) & 0xFu) | ((byte_en(s + j - 4u) >> 6) << 4));
        mn = float((byte_en(s + j + 4u) >> 4) | ((byte_en(s + j) >> 6) << 4));
    }
}
#endif

// Valor `l` (0..31) del trozo `t` de una fila que empieza en el byte `f`.
// Devuelve el trozo entero en `v` para reutilizar las escalas.
void trozo(uint f, uint t, out float v[32]) {
#if TIPO == 0  // F32
    for (uint l = 0; l < 32u; ++l) v[l] = uintBitsToFloat(w[(f >> 2) + t * 32u + l]);
#elif TIPO == 1  // F16
    for (uint l = 0; l < 32u; ++l) v[l] = f16_en(f + (t * 32u + l) * 2u);
#elif TIPO == 30  // BF16
    for (uint l = 0; l < 32u; ++l) {
        const uint b = f + (t * 32u + l) * 2u;
        v[l] = uintBitsToFloat(((w[b >> 2] >> ((b & 2u) * 8u)) & 0xFFFFu) << 16);
    }
#elif TIPO == 8  // Q8_0: d (f16) + 32 int8
    const uint b = f + t * 34u;
    const float d = f16_en(b);
    for (uint l = 0; l < 32u; ++l) v[l] = d * float(sbyte_en(b + 2u + l));
#elif TIPO == 2  // Q4_0: d + 16 bytes
    const uint b = f + t * 18u;
    const float d = f16_en(b);
    for (uint l = 0; l < 16u; ++l) {
        const uint q = byte_en(b + 2u + l);
        v[l] = d * (float(q & 0xFu) - 8.0);
        v[l + 16u] = d * (float(q >> 4) - 8.0);
    }
#elif TIPO == 12  // Q4_K: d, dmin, scales[12], qs[128]
    const uint b = f + (t >> 3) * 144u, s = t & 7u;
    const float d = f16_en(b), dmin = f16_en(b + 2u);
    float sc, mn;
    escala_min(s, b + 4u, sc, mn);
    const float d1 = d * sc, m1 = dmin * mn;
    const uint q = b + 16u + 32u * (s >> 1);
    const bool alto = (s & 1u) != 0u;
    for (uint l = 0; l < 32u; ++l) {
        const uint c = byte_en(q + l);
        v[l] = d1 * float(alto ? (c >> 4) : (c & 0xFu)) - m1;
    }
#elif TIPO == 13  // Q5_K: d, dmin, scales[12], qh[32], qs[128]
    const uint b = f + (t >> 3) * 176u, s = t & 7u;
    const float d = f16_en(b), dmin = f16_en(b + 2u);
    float sc, mn;
    escala_min(s, b + 4u, sc, mn);
    const float d1 = d * sc, m1 = dmin * mn;
    const uint q = b + 48u + 32u * (s >> 1);
    const bool alto = (s & 1u) != 0u;
    for (uint l = 0; l < 32u; ++l) {
        const uint c = byte_en(q + l);
        const uint h = (byte_en(b + 16u + l) >> s) & 1u;
        v[l] = d1 * float((alto ? (c >> 4) : (c & 0xFu)) + 16u * h) - m1;
    }
#elif TIPO == 14  // Q6_K: ql[128], qh[64], scales[16] (int8), d
    const uint b = f + (t >> 3) * 210u, s = t & 7u;
    const float d = f16_en(b + 208u);
    const uint n = s >> 2, r = s & 3u;
    for (uint l = 0; l < 32u; ++l) {
        const uint ql = byte_en(b + 64u * n + l + ((r & 1u) != 0u ? 32u : 0u));
        const uint qh = byte_en(b + 128u + 32u * n + l);
        const uint lo = r < 2u ? (ql & 0xFu) : (ql >> 4);
        const int q = int(lo | (((qh >> (2u * r)) & 3u) << 4)) - 32;
        const float sc = float(sbyte_en(b + 192u + 8u * n + (l >> 4) + 2u * r));
        v[l] = d * sc * float(q);
    }
#elif TIPO == 3  // Q4_1: d, m + 16 bytes
    const uint b = f + t * 20u;
    const float d = f16_en(b), m = f16_en(b + 2u);
    for (uint l = 0; l < 16u; ++l) {
        const uint q = byte_en(b + 4u + l);
        v[l] = d * float(q & 0xFu) + m;
        v[l + 16u] = d * float(q >> 4) + m;
    }
#elif TIPO == 6  // Q5_0: d, qh (32 bits), 16 bytes
    const uint b = f + t * 22u;
    const float d = f16_en(b);
    const uint qh = u32_en(b + 2u);
    for (uint l = 0; l < 16u; ++l) {
        const uint q = byte_en(b + 6u + l);
        const uint h0 = ((qh >> l) << 4) & 0x10u, h1 = (qh >> (l + 12u)) & 0x10u;
        v[l] = d * (float((q & 0xFu) | h0) - 16.0);
        v[l + 16u] = d * (float((q >> 4) | h1) - 16.0);
    }
#elif TIPO == 7  // Q5_1: d, m, qh, 16 bytes
    const uint b = f + t * 24u;
    const float d = f16_en(b), m = f16_en(b + 2u);
    const uint qh = u32_en(b + 4u);
    for (uint l = 0; l < 16u; ++l) {
        const uint q = byte_en(b + 8u + l);
        const uint h0 = ((qh >> l) << 4) & 0x10u, h1 = (qh >> (l + 12u)) & 0x10u;
        v[l] = d * float((q & 0xFu) | h0) + m;
        v[l + 16u] = d * float((q >> 4) | h1) + m;
    }
#elif TIPO == 20  // IQ4_NL: d + 16 bytes, valores de una tabla
    const uint b = f + t * 18u;
    const float d = f16_en(b);
    for (uint l = 0; l < 16u; ++l) {
        const uint q = byte_en(b + 2u + l);
        v[l] = d * kIQ4NL[q & 0xFu];
        v[l + 16u] = d * kIQ4NL[q >> 4];
    }
#elif TIPO == 39  // MXFP4: e (E8M0) + 16 bytes
    const uint b = f + t * 17u;
    const uint e = byte_en(b);
    const float d = uintBitsToFloat(e < 2u ? (0x00200000u << e) : ((e - 1u) << 23));
    for (uint l = 0; l < 16u; ++l) {
        const uint q = byte_en(b + 1u + l);
        v[l] = d * kMXFP4[q & 0xFu];
        v[l + 16u] = d * kMXFP4[q >> 4];
    }
#elif TIPO == 23  // IQ4_XS: d, scales_h, scales_l[4], qs[128]
    const uint b = f + (t >> 3) * 136u, s = t & 7u;
    const float d = f16_en(b);
    const uint sh = (w[b >> 2] >> (((b + 2u) & 2u) * 8u)) & 0xFFFFu;
    const uint ls = ((byte_en(b + 4u + (s >> 1)) >> (4u * (s & 1u))) & 0xFu) | (((sh >> (2u * s)) & 3u) << 4);
    const float dl = d * (float(ls) - 32.0);
    for (uint l = 0; l < 16u; ++l) {
        const uint q = byte_en(b + 8u + 16u * s + l);
        v[l] = dl * kIQ4NL[q & 0xFu];
        v[l + 16u] = dl * kIQ4NL[q >> 4];
    }
#elif TIPO == 10  // Q2_K: scales[16], qs[64], d, dmin
    const uint b = f + (t >> 3) * 84u, s = t & 7u;
    const float d = f16_en(b + 80u), dmin = f16_en(b + 82u);
    const uint n = s >> 2, j = s & 3u, sh = 2u * j;
    for (uint mitad = 0; mitad < 2u; ++mitad) {
        const uint sc = byte_en(b + 8u * n + 2u * j + mitad);
        const float dl = d * float(sc & 0xFu), ml = dmin * float(sc >> 4);
        for (uint l = 0; l < 16u; ++l) {
            const uint q = byte_en(b + 16u + 32u * n + 16u * mitad + l);
            v[16u * mitad + l] = dl * float((q >> sh) & 3u) - ml;
        }
    }
#elif TIPO == 11  // Q3_K: hmask[32], qs[64], scales[12], d
    const uint b = f + (t >> 3) * 110u, s = t & 7u;
    const float d = f16_en(b + 108u);
    const uint n = s >> 2, j = s & 3u, sh = 2u * j, mbit = 4u * n + j;
    for (uint mitad = 0; mitad < 2u; ++mitad) {
        const uint i = 8u * n + 2u * j + mitad, g = i >> 2, k = i & 3u;
        const uint r = b + 96u;
        uint sc;
        if (g == 0u) sc = (byte_en(r + k) & 0xFu) | ((byte_en(r + 8u + k) & 3u) << 4);
        else if (g == 1u) sc = (byte_en(r + 4u + k) & 0xFu) | (((byte_en(r + 8u + k) >> 2) & 3u) << 4);
        else if (g == 2u) sc = (byte_en(r + k) >> 4) | (((byte_en(r + 8u + k) >> 4) & 3u) << 4);
        else sc = (byte_en(r + 4u + k) >> 4) | (((byte_en(r + 8u + k) >> 6) & 3u) << 4);
        const float dl = d * (float(sc) - 32.0);
        for (uint l = 0; l < 16u; ++l) {
            const uint q = byte_en(b + 32u + 32u * n + 16u * mitad + l);
            const uint hm = byte_en(b + 16u * mitad + l);
            const int val = int((q >> sh) & 3u) - (((hm >> mbit) & 1u) != 0u ? 0 : 4);
            v[16u * mitad + l] = dl * float(val);
        }
    }
#else
#error formato no soportado
#endif
}

