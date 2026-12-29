// cece_cpu.rs - ⚡ los expertos que calcula la CPU, más rápidos que en LocalMaxxer (lo añade cmake/localmaxxer.cmake a su motor).
//
// Su motor hace estas cuentas de 32 en 32 pesos (AVX2), y con Q2_K y Q3_K los descomprime uno a uno.  Aquí:
//   · con AVX-512 (Ryzen 7000 y siguientes, Intel de 11ª, Xeon) van de 64 en 64, y las tablas de los IQ se consultan de 64 en 64 (VBMI);
//   · Q2_K y Q3_K tienen cuentas propias también con AVX2.
// Salen los mismos números: por dentro son sumas de enteros, exactas (lo comprueban las pruebas de abajo contra quant.rs, peso a peso).
//
// Todos los formatos se abren igual, de 256 en 256 pesos: w (sin signo) · sc (la escala de cada trozo) · d, menos una corrección con las
// sumas de x de 16 en 16 (b16), que es lo que quita el desplazamiento de los formatos que lo tienen.
#![cfg(target_arch = "x86_64")]

use crate::iqgrid::{IQ2XS_GRID, IQ2XXS_GRID, IQ3S_GRID, IQ3XXS_GRID};
use crate::kernels::Q8K;
use crate::quant::KVALUES_IQ4NL;
use std::arch::x86_64::*;
use std::sync::OnceLock;

/// Con AVX-512 y todo lo que se usa aquí.  LMX_NO512=1 lo apaga (para comparar).
#[inline]
pub fn hay() -> bool {
    static F: OnceLock<bool> = OnceLock::new();
    *F.get_or_init(|| {
        std::env::var("LMX_NO512").is_err()
            && is_x86_feature_detected!("avx512f")
            && is_x86_feature_detected!("avx512bw")
            && is_x86_feature_detected!("avx512vl")
            && is_x86_feature_detected!("avx512dq")
            && is_x86_feature_detected!("avx512vnni")
            && is_x86_feature_detected!("avx512vbmi")
            && is_x86_feature_detected!("avx512bitalg")
            && is_x86_feature_detected!("bmi2")
            && is_x86_feature_detected!("f16c")
    })
}

const SABE: [u32; 10] = [10, 11, 12, 13, 14, 16, 17, 18, 21, 23];

/// ¿Con AVX-512 este formato, con n vectores a la vez?  Con uno solo no gana en todas las CPU (en las de Intel, Q4_K sale igual o peor):
/// la primera vez se miden las dos formas, un par de milésimas, y se queda la mejor de cada formato.
#[inline]
pub fn usa(ty: u32, n: usize, vieja: fn(u32, &[u8], &Q8K) -> f32) -> bool {
    static MEJOR: OnceLock<[u32; 2]> = OnceLock::new(); // (un bit por formato: con uno, y con varios)
    let m = MEJOR.get_or_init(|| {
        if !hay() {
            return [0, 0];
        }
        let todos = SABE.iter().fold(0, |m, t| m | 1u32 << t);
        let x = crate::kernels::quantize_k(&(0..2048).map(|i| (i % 97) as f32 - 48.0).collect::<Vec<_>>());
        let mut una = 0;
        for ty in SABE {
            let largo = 8 * largo(ty);
            let filas: Vec<u8> = (0..32 * largo as u32).map(|i| (i.wrapping_mul(2654435761) >> 24) as u8 & 0x3F).collect();
            let mut t = [f64::MAX; 2];
            for _ in 0..10 {
                for (forma, t) in t.iter_mut().enumerate() {
                    let t0 = std::time::Instant::now();
                    for f in filas.chunks_exact(largo) {
                        std::hint::black_box(if forma == 0 { vieja(ty, f, &x) } else { unsafe { fila_512(ty, f, [&x])[0] } });
                    }
                    *t = t.min(t0.elapsed().as_secs_f64());
                }
            }
            una |= u32::from(t[1] < t[0]) << ty;
        }
        [una, todos]
    });
    ty < 32 && m[usize::from(n > 1)] >> ty & 1 == 1
}

#[repr(C, align(64))]
struct Tabla<T>(T);

const fn repetidos16(por: usize) -> [[u16; 32]; 4] {
    let mut t = [[0u16; 32]; 4];
    let mut j = 0;
    while j < 4 {
        let mut i = 0;
        while i < 32 {
            t[j][i] = ((j * 32 + i) / por) as u16;
            i += 1;
        }
        j += 1;
    }
    t
}
static DE_32: Tabla<[[u16; 32]; 4]> = Tabla(repetidos16(16)); // (una escala cada 32 pesos)
static DE_16: Tabla<[[u16; 32]; 4]> = Tabla(repetidos16(8)); //  (una cada 16)

// Las rejillas de los IQ, apretadas: cada valor es uno de 4 (2 bits) o de 8 (3 bits), y cada entrada va en dos bytes.
const fn codigo(v: u8, niveles: &[u8; 8]) -> u16 {
    let mut i = 0;
    while i < 8 {
        if niveles[i] == v {
            return i as u16;
        }
        i += 1;
    }
    panic!("un valor que no está en la rejilla")
}
const NIVELES2: [u8; 8] = [8, 25, 43, 0, 0, 0, 0, 0];
const NIVELES3: [u8; 8] = [4, 12, 20, 28, 36, 44, 52, 62];
const NIVELES3S: [u8; 8] = [1, 3, 5, 7, 9, 11, 13, 15];

const fn apretar2(g: &[u64; 256]) -> [[u8; 256]; 2] {
    let mut t = [[0u8; 256]; 2];
    let mut i = 0;
    while i < 256 {
        let mut v = 0u16;
        let mut k = 0;
        while k < 8 {
            v |= codigo((g[i] >> (8 * k)) as u8, &NIVELES2) << (2 * k);
            k += 1;
        }
        t[0][i] = v as u8;
        t[1][i] = (v >> 8) as u8;
        i += 1;
    }
    t
}
const fn apretar3<const N: usize>(g: &[u32; N], niveles: &[u8; 8]) -> [[u8; N]; 2] {
    let mut t = [[0u8; N]; 2];
    let mut i = 0;
    while i < N {
        let v = g[i];
        t[0][i] = (codigo(v as u8, niveles) | codigo((v >> 8) as u8, niveles) << 3) as u8;
        t[1][i] = (codigo((v >> 16) as u8, niveles) | codigo((v >> 24) as u8, niveles) << 3) as u8;
        i += 1;
    }
    t
}
static R2XXS: Tabla<[[u8; 256]; 2]> = Tabla(apretar2(&IQ2XXS_GRID));
static R2XS: Tabla<[u16; 512]> = {
    let mut t = [0u16; 512];
    let mut i = 0;
    while i < 512 {
        let mut k = 0;
        while k < 8 {
            t[i] |= codigo((IQ2XS_GRID[i] >> (8 * k)) as u8, &NIVELES2) << (2 * k);
            k += 1;
        }
        i += 1;
    }
    Tabla(t)
};
static R3XXS: Tabla<[[u8; 256]; 2]> = Tabla(apretar3(&IQ3XXS_GRID, &NIVELES3));
static R3S: Tabla<[[u8; 512]; 2]> = Tabla(apretar3(&IQ3S_GRID, &NIVELES3S));

// De código a valor, repetido: vpermb mira 6 bits, y así no hay que borrar los que sobran.
const fn valores(niveles: &[u8; 8], cuantos: usize) -> [u8; 64] {
    let mut t = [0u8; 64];
    let mut i = 0;
    while i < 64 {
        t[i] = niveles[i % cuantos];
        i += 1;
    }
    t
}
static V2: Tabla<[u8; 64]> = Tabla(valores(&NIVELES2, 4));
static V3: Tabla<[u8; 64]> = Tabla(valores(&NIVELES3, 8));
static V3S: Tabla<[u8; 64]> = Tabla(valores(&NIVELES3S, 8));
static V4: Tabla<[u8; 64]> = {
    let mut t = [0u8; 64];
    let mut i = 0;
    while i < 64 {
        t[i] = KVALUES_IQ4NL[i % 16].unsigned_abs();
        i += 1;
    }
    Tabla(t)
};

struct Bloque {
    w: [__m512i; 4],
    neg: [u64; 4], // (qué pesos son negativos, en los formatos que guardan el signo aparte)
    sc: [__m512i; 4],
    d: f32,
    quita: __m256i, // (por cada 16 pesos, cuánto se quita)
    dm: f32,
}

const fn largo(ty: u32) -> usize {
    match ty {
        10 => 84,
        11 => 110,
        12 => 144,
        13 => 176,
        14 => 210,
        16 => 66,
        17 => 74,
        18 => 98,
        21 => 110,
        _ => 136,
    }
}
const fn con_signo(ty: u32) -> bool {
    matches!(ty, 16 | 17 | 18 | 21 | 23)
}

#[inline(always)]
unsafe fn u16_en(p: *const u8) -> u16 {
    std::ptr::read_unaligned(p as *const u16)
}
#[inline(always)]
unsafe fn u32_en(p: *const u8) -> u32 {
    std::ptr::read_unaligned(p as *const u32)
}
#[inline(always)]
unsafe fn u64_en(p: *const u8) -> u64 {
    std::ptr::read_unaligned(p as *const u64)
}
#[inline]
#[target_feature(enable = "avx,f16c")]
unsafe fn medio(p: *const u8) -> f32 {
    _mm_cvtss_f32(_mm_cvtph_ps(_mm_cvtsi32_si128(u16_en(p) as i32)))
}

/// Las 8 escalas y las 8 correcciones (6 bits) de Q4_K y Q5_K, en bytes.
#[inline(always)]
unsafe fn escalas_k(p: *const u8) -> (u64, u64) {
    let (u0, u1, u2) = (u32_en(p), u32_en(p.add(4)), u32_en(p.add(8)));
    let e = (u0 & 0x3f3f3f3f) as u64 | ((((u2 & 0x0f0f0f0f) | (((u0 >> 6) & 0x03030303) << 4)) as u64) << 32);
    let m = (u1 & 0x3f3f3f3f) as u64 | (((((u2 >> 4) & 0x0f0f0f0f) | (((u1 >> 6) & 0x03030303) << 4)) as u64) << 32);
    (e, m)
}

/// Las 16 escalas (6 bits, menos 32) de Q3_K.
#[inline]
#[target_feature(enable = "avx2")]
unsafe fn escalas_3(p: *const u8) -> __m128i {
    let l = _mm_loadl_epi64(p as *const __m128i);
    let n = _mm_set1_epi8(15);
    let bajos = _mm_unpacklo_epi64(_mm_and_si128(l, n), _mm_and_si128(_mm_srli_epi16(l, 4), n));
    let h = _mm_srlv_epi32(_mm_set1_epi32(u32_en(p.add(8)) as i32), _mm_setr_epi32(0, 2, 4, 6));
    let altos = _mm_slli_epi16(_mm_and_si128(h, _mm_set1_epi8(3)), 4);
    _mm_sub_epi8(_mm_or_si128(bajos, altos), _mm_set1_epi8(32))
}

#[inline]
#[target_feature(enable = "avx512f,avx512bw,avx512vl")]
unsafe fn una_cada_32(e: __m128i) -> [__m512i; 4] {
    let v = _mm512_castsi128_si512(e);
    std::array::from_fn(|j| _mm512_permutexvar_epi16(_mm512_load_si512(DE_32.0[j].as_ptr() as *const __m512i), v))
}
#[inline]
#[target_feature(enable = "avx512f,avx512bw,avx512vl")]
unsafe fn una_cada_16(e: __m256i) -> [__m512i; 4] {
    let v = _mm512_castsi256_si512(e);
    std::array::from_fn(|j| _mm512_permutexvar_epi16(_mm512_load_si512(DE_16.0[j].as_ptr() as *const __m512i), v))
}

/// De los 7 bits de signo de cada 8 pesos, los 8 (el octavo hace que sean pares).
#[inline]
#[target_feature(enable = "avx512f,avx512bw,avx512vl,avx512bitalg")]
unsafe fn signos(siete: __m256i) -> [u64; 4] {
    let par = _mm256_slli_epi16(_mm256_popcnt_epi8(siete), 7);
    let mut neg = [0u64; 4];
    _mm256_storeu_si256(neg.as_mut_ptr() as *mut __m256i, _mm256_ternarylogic_epi32(_mm256_set1_epi8(-128), par, siete, 0xCA));
    neg
}

/// Los 7 bits de signo de cada 8 pesos (el octavo hace que sean pares) y la escala, de los 8 u32 de IQ2_XXS e IQ3_XXS.
#[inline]
#[target_feature(enable = "avx512f,avx512bw,avx512vl,avx512vbmi,avx512bitalg")]
unsafe fn signos_y_escalas(s: __m256i) -> ([u64; 4], [__m512i; 4]) {
    let v = _mm256_multishift_epi64_epi8(_mm256_set1_epi64x(0x352E_2720_150E_0700), s);
    let neg = signos(_mm256_and_si256(v, _mm256_set1_epi8(0x7F)));
    let e = _mm256_cvtepi32_epi16(_mm256_or_si256(_mm256_srli_epi32(_mm256_and_si256(s, _mm256_set1_epi32(0xF000_0000u32 as i32)), 27), _mm256_set1_epi32(1)));
    (neg, una_cada_32(e))
}

/// 64 consultas a la vez en una tabla de 256 bytes (las dos: los dos bytes de cada entrada).
#[inline]
#[target_feature(enable = "avx512f,avx512bw,avx512vbmi")]
unsafe fn mirar256(t: &[[u8; 256]; 2], i: __m512i) -> [__m512i; 2] {
    let alto = _mm512_movepi8_mask(i);
    std::array::from_fn(|k| {
        let p = t[k].as_ptr() as *const __m512i;
        let a = _mm512_permutex2var_epi8(_mm512_load_si512(p), i, _mm512_load_si512(p.add(1)));
        let b = _mm512_permutex2var_epi8(_mm512_load_si512(p.add(2)), i, _mm512_load_si512(p.add(3)));
        _mm512_mask_blend_epi8(alto, a, b)
    })
}

/// Los 256 pesos de 32 entradas de dos bytes con 8 códigos de 2 bits.
#[inline]
#[target_feature(enable = "avx512f,avx512bw,avx512vbmi")]
unsafe fn pesos_de_2(p: __m512i) -> [__m512i; 4] {
    let donde = _mm512_set1_epi64(0x0E0C_0A08_0604_0200);
    let v = _mm512_load_si512(V2.0.as_ptr() as *const __m512i);
    let xs = [_mm512_castsi512_si128(p), _mm512_extracti32x4_epi32(p, 1), _mm512_extracti32x4_epi32(p, 2), _mm512_extracti32x4_epi32(p, 3)];
    std::array::from_fn(|j| _mm512_permutexvar_epi8(_mm512_multishift_epi64_epi8(donde, _mm512_cvtepu16_epi64(xs[j])), v))
}

/// De 64 entradas de dos bytes con 4 códigos de 3 bits, los 256 pesos.
#[inline]
#[target_feature(enable = "avx512f,avx512bw,avx512vbmi")]
unsafe fn pesos_de_3(b: [__m512i; 2], valores: &Tabla<[u8; 64]>) -> [__m512i; 4] {
    let (l, h) = (_mm512_unpacklo_epi8(b[0], b[1]), _mm512_unpackhi_epi8(b[0], b[1]));
    let donde = _mm512_set1_epi64(0x2B28_2320_0B08_0300);
    let v = _mm512_load_si512(valores.0.as_ptr() as *const __m512i);
    let ys = [_mm512_castsi512_si256(l), _mm512_extracti64x4_epi64(l, 1), _mm512_castsi512_si256(h), _mm512_extracti64x4_epi64(h, 1)];
    std::array::from_fn(|j| _mm512_permutexvar_epi8(_mm512_multishift_epi64_epi8(donde, _mm512_cvtepu16_epi32(ys[j])), v))
}

#[inline]
#[target_feature(enable = "avx512f,avx512bw,avx512vl,avx512dq,avx512vnni,avx512vbmi,avx512bitalg,bmi2,f16c,fma")]
unsafe fn abrir<const T: u32>(b: *const u8) -> Bloque {
    let nib = _mm512_set1_epi8(15);
    let cero = _mm256_setzero_si256();
    match T {
        10 | 11 => {
            let (qs, dp) = if T == 10 { (b.add(16), b.add(80)) } else { (b.add(32), b.add(108)) };
            let tres = _mm512_set1_epi8(3);
            let q = [_mm512_broadcast_i64x4(_mm256_loadu_si256(qs as *const __m256i)), _mm512_broadcast_i64x4(_mm256_loadu_si256(qs.add(32) as *const __m256i))];
            let (s0, s1) = (_mm512_setr_epi64(0, 0, 0, 0, 2, 2, 2, 2), _mm512_setr_epi64(4, 4, 4, 4, 6, 6, 6, 6));
            let mut w: [__m512i; 4] = std::array::from_fn(|j| _mm512_and_si512(_mm512_srlv_epi64(q[j / 2], if j % 2 == 0 { s0 } else { s1 }), tres));
            if T == 10 {
                let e = _mm_loadu_si128(b as *const __m128i);
                let n = _mm_set1_epi8(15);
                let sc = _mm256_cvtepu8_epi16(_mm_and_si128(e, n));
                let quita = _mm256_cvtepu8_epi16(_mm_and_si128(_mm_srli_epi16(e, 4), n));
                return Bloque { w, neg: [0; 4], sc: una_cada_16(sc), d: medio(dp), quita, dm: medio(dp.add(2)) };
            }
            let h = _mm512_broadcast_i64x4(_mm256_loadu_si256(b as *const __m256i));
            for (j, x) in w.iter_mut().enumerate() {
                let bits = _mm512_inserti64x4(_mm512_castsi256_si512(_mm256_set1_epi8((1u32 << (2 * j)) as i8)), _mm256_set1_epi8((2u32 << (2 * j)) as i8), 1);
                *x = _mm512_mask_add_epi8(*x, _mm512_test_epi8_mask(h, bits), *x, _mm512_set1_epi8(4));
            }
            let sc = _mm256_cvtepi8_epi16(escalas_3(b.add(96)));
            let d = medio(dp);
            Bloque { w, neg: [0; 4], sc: una_cada_16(sc), d, quita: _mm256_slli_epi16(sc, 2), dm: d }
        }
        12 | 13 => {
            let (e, m) = escalas_k(b.add(4));
            let qs = b.add(if T == 12 { 16 } else { 48 });
            let medios = _mm512_setr_epi64(0, 0, 0, 0, 4, 4, 4, 4);
            let mut w: [__m512i; 4] = std::array::from_fn(|j| {
                let q = _mm512_broadcast_i64x4(_mm256_loadu_si256(qs.add(32 * j) as *const __m256i));
                _mm512_and_si512(_mm512_srlv_epi64(q, medios), nib)
            });
            if T == 13 {
                let h = _mm512_broadcast_i64x4(_mm256_loadu_si256(b.add(16) as *const __m256i));
                for (j, x) in w.iter_mut().enumerate() {
                    let bits = _mm512_inserti64x4(_mm512_castsi256_si512(_mm256_set1_epi8((1u32 << (2 * j)) as i8)), _mm256_set1_epi8((2u32 << (2 * j)) as i8), 1);
                    *x = _mm512_mask_add_epi8(*x, _mm512_test_epi8_mask(h, bits), *x, _mm512_set1_epi8(16));
                }
            }
            let m = _mm_cvtsi64_si128(m as i64);
            Bloque { w, neg: [0; 4], sc: una_cada_32(_mm_cvtepu8_epi16(_mm_cvtsi64_si128(e as i64))), d: medio(b), quita: _mm256_cvtepu8_epi16(_mm_unpacklo_epi8(m, m)), dm: medio(b.add(2)) }
        }
        14 => {
            let l = [_mm512_loadu_si512(b as *const __m512i), _mm512_loadu_si512(b.add(64) as *const __m512i)];
            let h = [_mm512_broadcast_i64x4(_mm256_loadu_si256(b.add(128) as *const __m256i)), _mm512_broadcast_i64x4(_mm256_loadu_si256(b.add(160) as *const __m256i))];
            // (los dos bits de arriba, puestos ya en su sitio)
            let (a0, a1) = (_mm512_setr_epi64(4, 4, 4, 4, 2, 2, 2, 2), _mm512_setr_epi64(0, 0, 0, 0, 2, 2, 2, 2));
            let arriba = _mm512_set1_epi8(0x30);
            let w = std::array::from_fn(|j| {
                let (x, y) = (l[j / 2], h[j / 2]);
                let (x, y) = if j % 2 == 0 { (x, _mm512_sllv_epi64(y, a0)) } else { (_mm512_srli_epi16(x, 4), _mm512_srlv_epi64(y, a1)) };
                _mm512_or_si512(_mm512_and_si512(x, nib), _mm512_and_si512(y, arriba))
            });
            let sc = _mm256_cvtepi8_epi16(_mm_loadu_si128(b.add(192) as *const __m128i));
            let d = medio(b.add(208));
            Bloque { w, neg: [0; 4], sc: una_cada_16(sc), d, quita: _mm256_slli_epi16(sc, 5), dm: d }
        }
        16 => {
            let z = _mm512_loadu_si512(b.add(2) as *const __m512i);
            let i = _mm512_permutexvar_epi32(_mm512_setr_epi32(0, 2, 0, 2, 4, 6, 4, 6, 8, 10, 8, 10, 12, 14, 12, 14), z);
            let r = mirar256(&R2XXS.0, i);
            let w = pesos_de_2(_mm512_unpacklo_epi8(r[0], r[1]));
            let (neg, sc) = signos_y_escalas(_mm512_cvtepi64_epi32(_mm512_srli_epi64(z, 32)));
            Bloque { w, neg, sc, d: medio(b) * 0.125, quita: cero, dm: 0.0 }
        }
        17 => {
            // (cada u16: 9 bits de tabla y 7 de signo)
            let z = _mm512_loadu_si512(b.add(2) as *const __m512i);
            let t = R2XS.0.as_ptr() as *const __m512i;
            let bit = |n: u32| _mm512_test_epi16_mask(z, _mm512_set1_epi16(1 << n));
            let (b6, b7, b8) = (bit(6), bit(7), bit(8));
            let dos = |n: usize| _mm512_permutex2var_epi16(_mm512_load_si512(t.add(2 * n)), z, _mm512_load_si512(t.add(2 * n + 1)));
            let cuatro = |n: usize| _mm512_mask_blend_epi16(b6, dos(n), dos(n + 1));
            let ocho = |n: usize| _mm512_mask_blend_epi16(b7, cuatro(n), cuatro(n + 2));
            let w = pesos_de_2(_mm512_mask_blend_epi16(b8, ocho(0), ocho(4)));
            let neg = signos(_mm512_cvtepi16_epi8(_mm512_srli_epi16(z, 9)));
            let e = _mm_loadl_epi64(b.add(66) as *const __m128i);
            let n = _mm_set1_epi8(15);
            let e = _mm256_cvtepu8_epi16(_mm_unpacklo_epi8(_mm_and_si128(e, n), _mm_and_si128(_mm_srli_epi16(e, 4), n)));
            let sc = una_cada_16(_mm256_or_si256(_mm256_add_epi16(e, e), _mm256_set1_epi16(1)));
            Bloque { w, neg, sc, d: medio(b) * 0.125, quita: cero, dm: 0.0 }
        }
        18 => {
            let i = _mm512_permutexvar_epi64(_mm512_setr_epi64(0, 4, 1, 5, 2, 6, 3, 7), _mm512_loadu_si512(b.add(2) as *const __m512i));
            let w = pesos_de_3(mirar256(&R3XXS.0, i), &V3);
            let (neg, sc) = signos_y_escalas(_mm256_loadu_si256(b.add(66) as *const __m256i));
            Bloque { w, neg, sc, d: medio(b) * 0.25, quita: cero, dm: 0.0 }
        }
        21 => {
            let i = _mm512_loadu_si512(b.add(2) as *const __m512i);
            let (alto, noveno) = (_mm512_movepi8_mask(i), u64_en(b.add(66)));
            let orden = _mm512_setr_epi64(0, 4, 1, 5, 2, 6, 3, 7);
            let r = std::array::from_fn(|k| {
                let p = R3S.0[k].as_ptr() as *const __m512i;
                let par = |n: usize| _mm512_permutex2var_epi8(_mm512_load_si512(p.add(n)), i, _mm512_load_si512(p.add(n + 1)));
                let (a, c) = (_mm512_mask_blend_epi8(alto, par(0), par(2)), _mm512_mask_blend_epi8(alto, par(4), par(6)));
                _mm512_permutexvar_epi64(orden, _mm512_mask_blend_epi8(noveno, a, c))
            });
            let e = _pdep_u64(u32_en(b.add(106)) as u64, 0x1E1E_1E1E_1E1E_1E1E) | 0x0101_0101_0101_0101;
            let neg = [u64_en(b.add(74)), u64_en(b.add(82)), u64_en(b.add(90)), u64_en(b.add(98))];
            Bloque { w: pesos_de_3(r, &V3S), neg, sc: una_cada_32(_mm_cvtepu8_epi16(_mm_cvtsi64_si128(e as i64))), d: medio(b), quita: cero, dm: 0.0 }
        }
        _ => {
            let e = _pdep_u64(u32_en(b.add(4)) as u64, 0x0F0F_0F0F_0F0F_0F0F) | _pdep_u64(u16_en(b.add(2)) as u64, 0x3030_3030_3030_3030);
            let v = _mm512_load_si512(V4.0.as_ptr() as *const __m512i);
            let medios = _mm512_setr_epi64(0, 0, 4, 4, 0, 0, 4, 4);
            let mut neg = [0u64; 4];
            let w = std::array::from_fn(|j| {
                let q = _mm512_castsi256_si512(_mm256_loadu_si256(b.add(8 + 32 * j) as *const __m256i));
                let i = _mm512_srlv_epi64(_mm512_permutexvar_epi64(_mm512_setr_epi64(0, 1, 0, 1, 2, 3, 2, 3), q), medios);
                neg[j] = _mm512_testn_epi8_mask(i, _mm512_set1_epi8(8)); // (la primera mitad de la tabla son los negativos)
                _mm512_permutexvar_epi8(_mm512_and_si512(i, nib), v)
            });
            let e = _mm_sub_epi16(_mm_cvtepu8_epi16(_mm_cvtsi64_si128(e as i64)), _mm_set1_epi16(32));
            Bloque { w, neg, sc: una_cada_32(e), d: medio(b), quita: cero, dm: 0.0 }
        }
    }
}

#[target_feature(enable = "avx512f,avx512bw,avx512vl,avx512dq,avx512vnni,avx512vbmi,avx512bitalg,bmi2,f16c,fma")]
unsafe fn fila<const T: u32, const N: usize>(row: &[u8], qx: [&Q8K; N]) -> [f32; N] {
    let n = row.len() / largo(T);
    debug_assert!(qx.iter().all(|q| q.d.len() >= n && q.q.len() >= 256 * n && q.b16.len() >= 16 * n));
    let mut suma = [_mm512_setzero_ps(); N];
    let mut resta = [_mm256_setzero_ps(); N];
    for sb in 0..n {
        let b = abrir::<T>(row.as_ptr().add(sb * largo(T)));
        for t in 0..N {
            let xp = qx[t].q.as_ptr().add(sb * 256);
            let mut s = _mm512_setzero_si512();
            for j in 0..4 {
                let mut x = _mm512_loadu_si512(xp.add(64 * j) as *const __m512i);
                if con_signo(T) {
                    x = _mm512_mask_sub_epi8(x, b.neg[j], _mm512_setzero_si512(), x);
                }
                s = _mm512_dpwssd_epi32(s, _mm512_maddubs_epi16(b.w[j], x), b.sc[j]);
            }
            let dx = *qx[t].d.get_unchecked(sb);
            suma[t] = _mm512_fmadd_ps(_mm512_set1_ps(b.d * dx), _mm512_cvtepi32_ps(s), suma[t]);
            if !con_signo(T) {
                let c = _mm256_madd_epi16(b.quita, _mm256_loadu_si256(qx[t].b16.as_ptr().add(sb * 16) as *const __m256i));
                resta[t] = _mm256_fmadd_ps(_mm256_set1_ps(b.dm * dx), _mm256_cvtepi32_ps(c), resta[t]);
            }
        }
    }
    std::array::from_fn(|t| _mm512_reduce_add_ps(suma[t]) - if con_signo(T) { 0.0 } else { sumar8(resta[t]) })
}

#[inline]
#[target_feature(enable = "avx")]
unsafe fn sumar8(v: __m256) -> f32 {
    let x = _mm_add_ps(_mm256_castps256_ps128(v), _mm256_extractf128_ps(v, 1));
    let x = _mm_add_ps(x, _mm_movehl_ps(x, x));
    _mm_cvtss_f32(_mm_add_ss(x, _mm_shuffle_ps(x, x, 1)))
}

/// Una fila de pesos con N vectores.  Solo si usa(ty, …).
#[inline]
pub unsafe fn fila_512<const N: usize>(ty: u32, row: &[u8], qx: [&Q8K; N]) -> [f32; N] {
    match ty {
        10 => fila::<10, N>(row, qx),
        11 => fila::<11, N>(row, qx),
        12 => fila::<12, N>(row, qx),
        13 => fila::<13, N>(row, qx),
        14 => fila::<14, N>(row, qx),
        16 => fila::<16, N>(row, qx),
        17 => fila::<17, N>(row, qx),
        18 => fila::<18, N>(row, qx),
        21 => fila::<21, N>(row, qx),
        _ => fila::<23, N>(row, qx),
    }
}

/// Q2_K (10) y Q3_K (11) con AVX2, para las CPU sin AVX-512.
#[target_feature(enable = "avx2,fma,f16c")]
pub unsafe fn fila_256<const T: u32, const N: usize>(row: &[u8], qx: [&Q8K; N]) -> [f32; N] {
    let (tres, uno) = (_mm256_set1_epi8(3), _mm256_set1_epi8(1));
    let mut suma = [_mm256_setzero_ps(); N];
    let mut resta = [_mm256_setzero_ps(); N];
    for sb in 0..row.len() / largo(T) {
        let b = row.as_ptr().add(sb * largo(T));
        let (qs, d, dm, sc, quita);
        let h = _mm256_loadu_si256(b as *const __m256i);
        if T == 10 {
            let e = _mm_loadu_si128(b as *const __m128i);
            let n = _mm_set1_epi8(15);
            (qs, d, dm) = (b.add(16), medio(b.add(80)), medio(b.add(82)));
            sc = _mm_and_si128(e, n);
            quita = _mm256_cvtepu8_epi16(_mm_and_si128(_mm_srli_epi16(e, 4), n));
        } else {
            (qs, d) = (b.add(32), medio(b.add(108)));
            dm = d;
            sc = escalas_3(b.add(96));
            quita = _mm256_slli_epi16(_mm256_cvtepi8_epi16(sc), 2);
        }
        let mut esc = [0i16; 16];
        _mm256_storeu_si256(esc.as_mut_ptr() as *mut __m256i, _mm256_cvtepi8_epi16(sc));
        let mut s = [_mm256_setzero_si256(); N];
        for j in 0..8usize {
            let q = _mm256_loadu_si256(qs.add(32 * (j / 4)) as *const __m256i);
            let mut w = _mm256_and_si256(_mm256_srl_epi16(q, _mm_cvtsi32_si128(2 * (j % 4) as i32)), tres);
            if T == 11 {
                w = _mm256_or_si256(w, _mm256_slli_epi16(_mm256_and_si256(_mm256_srl_epi16(h, _mm_cvtsi32_si128(j as i32)), uno), 2));
            }
            let e = _mm256_set_m128i(_mm_set1_epi16(esc[2 * j + 1]), _mm_set1_epi16(esc[2 * j]));
            for t in 0..N {
                let x = _mm256_loadu_si256(qx[t].q.as_ptr().add(sb * 256 + 32 * j) as *const __m256i);
                s[t] = _mm256_add_epi32(s[t], _mm256_madd_epi16(_mm256_maddubs_epi16(w, x), e));
            }
        }
        for t in 0..N {
            let dx = *qx[t].d.get_unchecked(sb);
            suma[t] = _mm256_fmadd_ps(_mm256_set1_ps(d * dx), _mm256_cvtepi32_ps(s[t]), suma[t]);
            let c = _mm256_madd_epi16(quita, _mm256_loadu_si256(qx[t].b16.as_ptr().add(sb * 16) as *const __m256i));
            resta[t] = _mm256_fmadd_ps(_mm256_set1_ps(dm * dx), _mm256_cvtepi32_ps(c), resta[t]);
        }
    }
    std::array::from_fn(|t| sumar8(_mm256_sub_ps(suma[t], resta[t])))
}

#[cfg(test)]
mod pruebas {
    use super::*;
    use crate::{kernels, quant};

    #[test]
    fn igual_que_peso_a_peso() {
        let mut s = 0x9E37_79B9_7F4A_7C15u64;
        let mut az = || {
            s ^= s << 13;
            s ^= s >> 7;
            s ^= s << 17;
            s
        };
        const COLS: usize = 1024;
        let x: Vec<kernels::Q8K> = (0..4).map(|_| kernels::quantize_k(&(0..COLS).map(|_| (az() % 20001) as f32 / 10000.0 - 1.0).collect::<Vec<_>>())).collect();
        let qx = [&x[0], &x[1], &x[2], &x[3]];
        for ty in SABE {
            let b = largo(ty);
            for _ in 0..200 {
                let mut fila: Vec<u8> = (0..COLS / 256 * b).map(|_| (az() >> 20) as u8).collect();
                for sb in 0..COLS / 256 {
                    // (las escalas del bloque, números normales)
                    let donde: &[usize] = match ty {
                        10 => &[80, 82],
                        11 => &[108],
                        12 | 13 => &[0, 2],
                        14 => &[208],
                        _ => &[0],
                    };
                    for k in donde {
                        fila[sb * b + k + 1] = 0x20 + (az() % 8) as u8;
                    }
                }
                let mut p = vec![0f32; COLS];
                quant::dequantize(ty, &fila, COLS, &mut p).unwrap();
                let bueno: Vec<(f64, f64)> = qx
                    .iter()
                    .map(|q| p.iter().enumerate().map(|(i, w)| *w as f64 * q.q[i] as f64 * q.d[i / 256] as f64).fold((0.0, 0.0), |(s, t), v| (s + v, t + v.abs())))
                    .collect();
                let mira = |v: &[f32], que: &str| {
                    for (v, (b, tam)) in v.iter().zip(&bueno) {
                        assert!((*v as f64 - b).abs() <= 1e-6 * tam, "{que}, formato {ty}: {v} y no {b}");
                    }
                };
                if hay() {
                    mira(&unsafe { fila_512(ty, &fila, qx) }, "AVX-512");
                    mira(&unsafe { fila_512(ty, &fila, [qx[0]]) }, "AVX-512 de uno en uno");
                }
                if is_x86_feature_detected!("avx2") && ty == 10 {
                    mira(&unsafe { fila_256::<10, 4>(&fila, qx) }, "AVX2");
                }
                if is_x86_feature_detected!("avx2") && ty == 11 {
                    mira(&unsafe { fila_256::<11, 4>(&fila, qx) }, "AVX2");
                }
                let mut v = [0f32; 4];
                kernels::dot_k_multi(ty, &fila, &qx, &mut v);
                mira(&v, "por donde entra el motor");
            }
        }
    }
}
