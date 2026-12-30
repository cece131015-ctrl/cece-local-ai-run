// cece_ritmo.rs - 🥁 que la gráfica y la CPU se entiendan sin esperas (lo añade cmake/fast.cmake al motor de Fast Motor).
//
// 1) El buzón.  Con cada capa, la gráfica deja en un buzón qué expertos faltan y el vector con el que se calculan, y la CPU deja ahí el resultado.
//    En las NVIDIA el buzón está en la memoria de la tarjeta, y leerlo desde la CPU número a número es un viaje por el cable PCIe por cada número:
//    2048 por capa, más de la mitad del tiempo de cada palabra en una RTX 5060.  leer() lo trae en bloques de 64 bytes, y suelta() hace que lo
//    que escribe la CPU salga ya hacia la tarjeta (se queda en un buffer de escritura del procesador) y en orden: el aviso, después de los datos.
// 2) Las dos formas de escribir.  Todo en un envío (la gráfica espera a la CPU dentro) o capa a capa.  La primera debería ganar, pero si la CPU
//    llega tarde (expertos que hay que traer del SSD) hay que repetir el paso.  Ritmo mide las dos mientras escribe y sigue con la mejor.

/// Copia n números de la memoria de la tarjeta (o de cualquier otra).
///
/// # Safety
/// `de` tiene que poder leerse, y no puede solaparse con `a`.
#[inline]
pub unsafe fn leer(de: *const u32, a: &mut [u32]) {
    let n = a.len();
    let mut i = 0;
    #[cfg(target_arch = "x86_64")]
    if de as usize % 64 == 0 && is_x86_feature_detected!("avx2") {
        i = leer_avx2(de, a);
    }
    while i < n {
        a[i] = std::ptr::read_volatile(de.add(i));
        i += 1;
    }
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx2")]
unsafe fn leer_avx2(de: *const u32, a: &mut [u32]) -> usize {
    use std::arch::x86_64::*;
    let n = a.len() / 16 * 16;
    _mm_mfence(); // (que no valga nada que se hubiera leído antes de tiempo)
    let mut i = 0;
    while i < n {
        let x = _mm256_stream_load_si256(de.add(i) as *const __m256i);
        let y = _mm256_stream_load_si256(de.add(i + 8) as *const __m256i);
        _mm256_storeu_si256(a.as_mut_ptr().add(i) as *mut __m256i, x);
        _mm256_storeu_si256(a.as_mut_ptr().add(i + 8) as *mut __m256i, y);
        i += 16;
    }
    n
}

/// Lo escrito hasta aquí sale ya hacia la tarjeta, y antes que lo que se escriba después.
#[inline]
pub fn suelta() {
    std::sync::atomic::fence(std::sync::atomic::Ordering::SeqCst);
    #[cfg(target_arch = "x86_64")]
    unsafe {
        std::arch::x86_64::_mm_sfence()
    };
}

const SALTA: u32 = 2; // (los primeros pasos tras cambiar no cuentan)
const MIDE: u32 = 14;
const CADA: u32 = 256;
const CADA_MAX: u32 = 4096;

/// Qué forma de escribir va más rápida aquí: 0 = todo en un envío; 1 = capa a capa.
pub struct Ritmo {
    fija: bool,
    mejor: usize,
    ahora: usize,
    midiendo: Option<usize>, // (0: la mejor hasta ahora; 1: la otra)
    van: u32,
    suma: f64,
    ms: [f64; 2],
    cada: u32,
}

impl Ritmo {
    /// `obligada`: LMX_FORMA=0 o 1 (para comparar).
    pub fn nuevo(obligada: Option<usize>) -> Self {
        let mejor = obligada.unwrap_or(0).min(1);
        Ritmo { fija: obligada.is_some(), mejor, ahora: mejor, midiendo: Some(0), van: 0, suma: 0.0, ms: [0.0; 2], cada: CADA }
    }

    pub fn forma(&self) -> usize {
        self.ahora
    }

    pub fn nombre(&self) -> &'static str {
        ["in one go", "layer by layer"][self.mejor]
    }

    /// Lo que tardó una pasada con n palabras (con Turbo o copiando van varias a la vez: cada una de más cuesta como un tercio de la primera).
    /// Devuelve la frase para el registro si cambia de forma.
    pub fn paso(&mut self, seg: f64, n: usize) -> Option<String> {
        if self.fija || !seg.is_finite() || n == 0 {
            return None;
        }
        let seg = seg / (1.0 + 0.35 * (n - 1) as f64);
        self.van += 1;
        let Some(turno) = self.midiendo else {
            if self.van >= self.cada {
                (self.midiendo, self.van, self.suma) = (Some(0), SALTA, 0.0); // (la mejor ya está en marcha: no hace falta saltarse nada)
            }
            return None;
        };
        if self.van > SALTA {
            self.suma += seg;
        }
        if self.van < SALTA + MIDE {
            return None;
        }
        self.ms[self.ahora] = self.suma * 1e3 / MIDE as f64;
        (self.van, self.suma) = (0, 0.0);
        if turno == 0 {
            (self.midiendo, self.ahora) = (Some(1), 1 - self.mejor);
            return None;
        }
        let otra = 1 - self.mejor;
        let cambia = self.ms[otra] < 0.95 * self.ms[self.mejor];
        if cambia {
            self.mejor = otra;
        }
        self.cada = if cambia { CADA } else { (self.cada * 2).min(CADA_MAX) };
        (self.midiendo, self.ahora) = (None, self.mejor);
        cambia.then(|| {
            format!("writing {}: {:.1} ms per word ({:.1} the other way)", self.nombre(), self.ms[otra], self.ms[1 - otra])
        })
    }
}

/// Los expertos que le tocan a una palabra: los `n` de más nota (a igual nota, el de número más bajo), en orden.  Los `fijos` primeros, por su nota; entre
/// los demás, a los que ya están en la tarjeta se les suma `extra`.  Los mismos que ordenándolos todos, pero solo se ordenan los que se usan.
pub fn elige(nota: &[f32], extra: f32, fijos: usize, n: usize, esta: impl Fn(usize) -> bool) -> Vec<usize> {
    fn mejores(v: &mut [usize], n: usize, s: &[f32]) {
        let orden = |a: &usize, b: &usize| s[*b].total_cmp(&s[*a]).then(a.cmp(b));
        if n > 0 && n < v.len() {
            v.select_nth_unstable_by(n - 1, orden);
        }
        let n = n.min(v.len());
        v[..n].sort_unstable_by(orden);
    }
    let mut v: Vec<usize> = (0..nota.len()).collect();
    let fijos = fijos.min(n);
    if extra > 0.0 && fijos < n {
        mejores(&mut v, fijos, nota);
        let con: Vec<f32> = nota.iter().enumerate().map(|(e, x)| if esta(e) { x + extra } else { *x }).collect();
        mejores(&mut v[fijos..], n - fijos, &con);
    } else {
        mejores(&mut v, n, nota);
    }
    v.truncate(n);
    v
}

#[cfg(test)]
mod pruebas {
    use super::*;

    #[test]
    fn cece_lee_igual_en_bloques() {
        #[repr(align(64))]
        struct A([u32; 300]);
        let de = A(std::array::from_fn(|i| (i as u32).wrapping_mul(2654435761)));
        for (desde, n) in [(0usize, 0usize), (0, 1), (0, 16), (0, 40), (16, 256), (3, 100), (0, 300)] {
            let mut a = vec![0u32; n];
            unsafe { leer(de.0.as_ptr().add(desde), &mut a) };
            assert_eq!(a, de.0[desde..desde + n], "desde {desde}, {n}");
        }
        suelta();
    }

    fn corre(r: &mut Ritmo, n: usize, ms: [f64; 2]) -> f64 {
        (0..n).map(|_| { let t = ms[r.forma()] / 1e3; r.paso(t, 1); t }).sum::<f64>() * 1e3 / n as f64
    }

    #[test]
    fn cece_se_queda_con_la_forma_mas_rapida() {
        let mut r = Ritmo::nuevo(None);
        assert_eq!(r.forma(), 0);
        let media = corre(&mut r, 2000, [80.0, 40.0]);
        assert_eq!(r.forma(), 1);
        assert!(media < 43.0, "{media}");
        // (y si las cosas cambian, vuelve: la otra se mide de vez en cuando)
        corre(&mut r, 9000, [20.0, 40.0]);
        assert_eq!(r.forma(), 0);
        let media = corre(&mut Ritmo::nuevo(None), 2000, [30.0, 60.0]);
        assert!(media < 32.0, "{media}");
        // Empatadas, no baila.
        let mut r = Ritmo::nuevo(None);
        assert!((0..3000).all(|i| r.paso(0.030 + 0.0005 * (i % 3) as f64, 1).is_none()));
        // Con varias palabras a la vez también se decide, aunque no sean siempre las mismas.
        let mut r = Ritmo::nuevo(None);
        for i in 0..200usize {
            let n = 2 + i * 7 % 6;
            r.paso([0.080, 0.050][r.forma()] * (1.0 + 0.3 * (n - 1) as f64), n);
        }
        assert_eq!(r.forma(), 1);
        let mut r = Ritmo::nuevo(Some(1));
        corre(&mut r, 500, [1.0, 90.0]);
        assert_eq!(r.forma(), 1);
    }

    #[test]
    fn cece_elige_los_mismos_expertos() {
        let mut x = 7u32;
        let mut azar = || {
            x = x.wrapping_mul(1664525).wrapping_add(1013904223);
            x >> 8
        };
        for vez in 0..400 {
            // (con empates: pocas notas distintas la mitad de las veces)
            let nota: Vec<f32> = (0..256).map(|_| if vez % 2 == 0 { (azar() % 9) as f32 } else { azar() as f32 / 1e6 - 8.0 }).collect();
            let esta: Vec<bool> = (0..256).map(|_| azar() % 3 == 0).collect();
            for (extra, fijos, n) in [(0.0, 5, 8), (1.5, 5, 8), (1.5, 0, 8), (1.5, 8, 8), (0.4, 1, 6)] {
                let mut v: Vec<usize> = (0..256).collect();
                v.sort_by(|a, b| nota[*b].total_cmp(&nota[*a]).then(a.cmp(b)));
                if extra > 0.0 && fijos < n {
                    let s = |e: usize| if esta[e] { nota[e] + extra } else { nota[e] };
                    v[fijos..].sort_by(|a, b| s(*b).total_cmp(&s(*a)).then(a.cmp(b)));
                }
                v.truncate(n);
                assert_eq!(super::elige(&nota, extra, fijos, n, |e| esta[e]), v);
            }
        }
    }
}
