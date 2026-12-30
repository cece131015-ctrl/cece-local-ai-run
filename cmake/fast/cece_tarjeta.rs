// cece_tarjeta.rs - 🎯 cada matriz con el programa que mejor le va en esta tarjeta (lo añade cmake/fast.cmake al motor de Fast Motor).
//
// Más de la mitad de lo que hace la tarjeta por palabra son matrices por vectores que no son de expertos.  Tienen formas muy distintas (de 12288x2048 a
// 260x8192), y con un reparto del trabajo igual para todas, unas iban a lo que da la memoria y otras a un quinto.  Aquí:
//   · hay unos cuantos repartos (shaders/cece_mv.glsl y cece_mt.glsl); al abrir el modelo se miden con las matrices de verdad, unas décimas de
//     segundo entre todas, y cada forma se queda con el más rápido, si da el mismo resultado que el de siempre;
//   · los pesos IQ4_XS se quedan en sus 4 bits, exactos (antes se pasaban a 8, redondeando): la mitad de memoria, y sitio para más expertos.
//
// Para probar: LMX_NOMEJOR=1 lo apaga entero; LMX_NOC4=1, los 4 bits, y LMX_C4=1 los deja aunque sean más lentos.
use crate::gpu::{self, Gpu, GpuWeight};
use crate::hw::gpu::Vk;
use ash::vk;
use std::collections::HashMap;
use std::time::Instant;

/// (nombre, código, pesos que sabe leer, cuántos hilos por fila, cuántas filas hace cada grupo, cuántos vectores a la vez)
pub type Programa = (&'static str, &'static [u8], &'static str, usize, u32, usize);

macro_rules! lista {
    ($($n:ident $f:literal $l:literal $p:literal $r:literal $t:literal;)*) => { &[$((stringify!($n), gpu::$n, $f, $p, $l / $p * $r, $t)),*] };
}
const PROGRAMAS: &[Programa] = lista! {
    MG8_64_32_2 "mv_q8" 64 32 2 1;
    MG8_64_32_4 "mv_q8" 64 32 4 1;
    MG8_128_32_4 "mv_q8" 128 32 4 1;
    MG8_64_16_2 "mv_q8" 64 16 2 1;
    MG8_64_8_2 "mv_q8" 64 8 2 1;
    MG8_64_8_4 "mv_q8" 64 8 4 1;
    MG8_64_1_1 "mv_q8" 64 1 1 1;
    MG4_128_32_8 "mv_c4" 128 32 8 1;
    MG4_64_32_4 "mv_c4" 64 32 4 1;
    MG4_256_32_4 "mv_c4" 256 32 4 1;
    MG4_64_8_4 "mv_c4" 64 8 4 1;
    MG32_64_32_2 "mv_f32" 64 32 2 1;
    MG32_64_32_4 "mv_f32" 64 32 4 1;
    MG32_64_8_2 "mv_f32" 64 8 2 1;
    MT8_64_32_1_4 "mv_q8" 64 32 1 4;
    MT8_64_32_2_4 "mv_q8" 64 32 2 4;
    MT8_128_32_2_4 "mv_q8" 128 32 2 4;
    MT8_64_16_2_4 "mv_q8" 64 16 2 4;
    MT8_64_8_1_4 "mv_q8" 64 8 1 4;
    MT8_64_8_4_4 "mv_q8" 64 8 4 4;
    MT8_64_32_1_8 "mv_q8" 64 32 1 8;
    MT8_64_32_2_8 "mv_q8" 64 32 2 8;
    MT8_128_32_2_8 "mv_q8" 128 32 2 8;
    MT8_64_16_2_8 "mv_q8" 64 16 2 8;
    MT8_64_8_1_8 "mv_q8" 64 8 1 8;
    MT8_64_8_4_8 "mv_q8" 64 8 4 8;
    MT4_128_32_2_4 "mv_c4" 128 32 2 4;
    MT4_256_32_4_4 "mv_c4" 256 32 4 4;
    MT4_64_32_2_4 "mv_c4" 64 32 2 4;
    MT4_64_8_2_4 "mv_c4" 64 8 2 4;
    MT4_128_32_2_8 "mv_c4" 128 32 2 8;
    MT4_256_32_4_8 "mv_c4" 256 32 4 8;
    MT4_64_32_2_8 "mv_c4" 64 32 2 8;
    MT4_64_8_2_8 "mv_c4" 64 8 2 8;
};
/// Los de expertos (cece_ex.glsl): g, gate y up; d, down; y el formato.
const EXPERTOS: &[Programa] = lista! {
    XG4_128_32_2 "g4" 128 32 2 1;
    XG4_128_32_4 "g4" 128 32 4 1;
    XG4_64_16_2 "g4" 64 16 2 1;
    XG4_64_8_2 "g4" 64 8 2 1;
    XD4_64_32_2 "d4" 64 32 2 1;
    XD4_128_32_4 "d4" 128 32 4 1;
    XD4_128_32_8 "d4" 128 32 8 1;
    XD4_64_16_2 "d4" 64 16 2 1;
    XD4_64_8_2 "d4" 64 8 2 1;
    XG5_128_32_2 "g5" 128 32 2 1;
    XG5_128_32_4 "g5" 128 32 4 1;
    XG5_64_16_2 "g5" 64 16 2 1;
    XG5_64_8_2 "g5" 64 8 2 1;
    XD5_64_32_2 "d5" 64 32 2 1;
    XD5_128_32_4 "d5" 128 32 4 1;
    XD5_128_32_8 "d5" 128 32 8 1;
    XD5_64_16_2 "d5" 64 16 2 1;
    XD5_64_8_2 "d5" 64 8 2 1;
    XG7_128_32_2 "g7" 128 32 2 1;
    XG7_128_32_4 "g7" 128 32 4 1;
    XG7_64_16_2 "g7" 64 16 2 1;
    XG7_64_8_2 "g7" 64 8 2 1;
    XD7_64_32_2 "d7" 64 32 2 1;
    XD7_128_32_4 "d7" 128 32 4 1;
    XD7_128_32_8 "d7" 128 32 8 1;
    XD7_64_16_2 "d7" 64 16 2 1;
    XD7_64_8_2 "d7" 64 8 2 1;
    XG8_128_32_2 "g8" 128 32 2 1;
    XG8_128_32_4 "g8" 128 32 4 1;
    XG8_64_16_2 "g8" 64 16 2 1;
    XG8_64_8_2 "g8" 64 8 2 1;
    XD8_64_32_2 "d8" 64 32 2 1;
    XD8_128_32_4 "d8" 128 32 4 1;
    XD8_128_32_8 "d8" 128 32 8 1;
    XD8_64_16_2 "d8" 64 16 2 1;
    XD8_64_8_2 "d8" 64 8 2 1;
};

pub fn de_expertos(formato: u32, parte: usize) -> impl Iterator<Item = &'static Programa> {
    let que = format!("{}{formato}", ["g", "d"][parte]);
    EXPERTOS.iter().filter(move |p| p.2 == que)
}
const MUCHAS: usize = 32; // (palabras a la vez, para probar mm_c4)
const COLS: usize = 8192;
const PLAZO: f64 = 1.0; // (segundos)

fn puesto(que: &str) -> bool {
    std::env::var(que).is_ok()
}

/// ¿Está el programa en la tarjeta?  Se ponen según hacen falta: cada uno es un rato del controlador.
pub fn pon(g: &mut Gpu, p: &Programa) -> bool {
    (p.5 == 1 || g.dot8) && (g.tiene(p.0) || g.add_pipeline(p.0, p.1).is_ok())
}

struct Banco {
    x: u64,
    y: (u64, ash::vk::Buffer),
    antes: u64,
}

impl Banco {
    fn abre(g: &mut Gpu, filas: usize) -> Result<Banco, String> {
        let antes = g.vram_used;
        let x: Vec<u8> = (0..MUCHAS * COLS).flat_map(|i| ((i.wrapping_mul(2654435761) >> 12 & 2047) as f32 * 1e-3 - 1.0).to_le_bytes()).collect();
        let (xa, xb) = g.buffer(x.len() as u64)?;
        g.upload(xb, 0, &x)?;
        let y = g.buffer((MUCHAS * filas.min(1 << 15)).max(8 * filas) as u64 * 4)?;
        Ok(Banco { x: xa, y, antes })
    }

    fn cierra(self, g: &mut Gpu) {
        let _ = g.submit_wait();
        g.suelta_ultimo();
        g.suelta_ultimo();
        g.vram_used = self.antes;
    }

    /// Lo que tarda una matriz de esta forma por n vectores.  `ms`: varias distintas (si no, la segunda vez estarían en la caché de la tarjeta).
    fn mide(&self, g: &mut Gpu, ms: &[GpuWeight], n: usize, veces: usize) -> Result<f64, String> {
        let mut t = f64::MAX;
        for _ in 0..3 {
            let t0 = Instant::now();
            for i in 0..veces {
                gpu::mm(g, &ms[i % ms.len()], self.x, self.y.0, n, ms[0].cols);
                g.barrier();
            }
            g.submit_wait()?;
            t = t.min(t0.elapsed().as_secs_f64() / veces as f64);
        }
        Ok(t)
    }

    fn sale(&self, g: &mut Gpu, m: &GpuWeight, n: usize) -> Result<Vec<f32>, String> {
        gpu::mm(g, m, self.x, self.y.0, n, m.cols);
        g.barrier();
        g.download_f32(self.y.1, 0, n * m.rows)
    }
}

/// ¿Es lo mismo?  (La suma va en otro orden: cambia la última cifra.)
pub fn igual(a: &[f32], b: &[f32], tanto: f32) -> bool {
    let tam = a.iter().fold(0f32, |m, v| m.max(v.abs()));
    tam > 0.0 && a.len() == b.len() && a.iter().zip(b).all(|(a, b)| (a - b).abs() <= tanto * tam)
}

/// Para cada forma de matriz de `pesos`, el mejor programa.  `varias`: también para 2 a 8 palabras a la vez.
pub fn elige(g: &mut Gpu, pesos: &HashMap<String, GpuWeight>, varias: bool) -> Result<(), String> {
    if puesto("LMX_NOMEJOR") || g.relays() {
        return Ok(()); // (en Mac hay otros programas, hechos para Apple)
    }
    let t0 = Instant::now();
    let mut formas: HashMap<(&'static str, usize, usize), Vec<GpuWeight>> = HashMap::new();
    let mut nombres: Vec<&String> = pesos.keys().collect();
    nombres.sort();
    for n in nombres {
        let m = pesos[n];
        if matches!(m.kind, "mv_q8" | "mv_c4" | "mv_f32") && m.rows >= 16 && m.rows * m.cols >= 1 << 16 && m.cols % 32 == 0 && m.cols <= COLS && m.qs % 16 == 0 {
            formas.entry((m.kind, m.rows, m.cols)).or_default().push(m);
        }
    }
    let Some(filas) = formas.keys().map(|k| k.1).max() else { return Ok(()) };
    let b = Banco::abre(g, filas)?;
    let r = compara(g, &b, &formas, varias);
    b.cierra(g);
    let (antes, ahora) = r?;
    crate::ipc::log("info", format!("dense matrices: the best program for each of {} shapes, {:.1} ms per word now, {:.1} ms before (measured in {:.1}s)", formas.len(), ahora * 1e3, antes * 1e3, t0.elapsed().as_secs_f64()));
    Ok(())
}

fn compara(g: &mut Gpu, b: &Banco, formas: &HashMap<(&'static str, usize, usize), Vec<GpuWeight>>, varias: bool) -> Result<(f64, f64), String> {
    let mut suma = (0.0, 0.0);
    // Las que más pesan en cada palabra, primero: si en un segundo no da tiempo (una gráfica integrada), las demás se quedan como estaban.
    let mut claves: Vec<_> = formas.iter().flat_map(|(k, ms)| [1usize, 4, 8].map(|n| (k.1 * k.2 * ms.len() / if n == 1 { 1 } else { 4 }, *k, n))).collect();
    claves.sort_by(|a, b| b.0.cmp(&a.0).then(a.1.cmp(&b.1)).then(a.2.cmp(&b.2)));
    let t0 = Instant::now();
    for (_, (kind, filas, cols), n) in claves {
        let ms = &formas[&(kind, filas, cols)];
        {
            if n > 1 && (!varias || kind == "mv_f32") || t0.elapsed().as_secs_f64() > PLAZO {
                continue;
            }
            let exacto = b.sale(g, &ms[0], 1)?;
            let clave = (kind, filas, cols, n);
            if kind != "mv_c4" && g.mejores.contains_key(&clave) {
                continue; // (ya medida: el modelo de Turbo tiene alguna igual)
            }
            // Lo que hay: el de siempre, o en 4 bits el que se probó en vale_c4().
            let una = b.mide(g, ms, n, 1)?;
            let veces = ((1.5e-3 / una.max(1e-9)) as usize).clamp(1, 24);
            let bueno = b.sale(g, &ms[0], n)?;
            let antes = b.mide(g, ms, n, veces)?;
            // (con varias palabras, x va en 8 bits: tiene que parecerse a lo exacto.  El de siempre suma de 32 en 32 hilos, y en una tarjeta que
            // los lleva de 8 en 8 o de 16 en 16 no vale: entonces, cualquiera que valga, y si no hay, sin 8 bits)
            let vale = igual(&exacto, &bueno[..filas], 3e-2);
            let (mut mejor, mut queda) = (antes * 0.97, g.mejores.get(&clave).copied());
            if !vale {
                (mejor, queda) = (f64::MAX, Some(("", 1)));
            }
            for p in PROGRAMAS.iter().filter(|p| p.2 == kind && p.5 == n && cols / 32 % p.3 == 0) {
                if g.malos.contains(&p.0) || !pon(g, p) {
                    continue;
                }
                let anterior = g.mejores.insert(clave, (p.0, p.4));
                let sale = b.sale(g, &ms[0], n)?;
                let t = if if vale { igual(&bueno, &sale, 1e-4) } else { igual(&exacto, &sale[..filas], 3e-2) } { b.mide(g, ms, n, veces)? } else { f64::MAX };
                if t < mejor {
                    (mejor, queda) = (t, Some((p.0, p.4)));
                }
                match anterior {
                    Some(a) => g.mejores.insert(clave, a),
                    None => g.mejores.remove(&clave),
                };
            }
            if let Some(q) = queda {
                g.mejores.insert(clave, q);
            }
            if n == 1 {
                suma.0 += antes * ms.len() as f64;
                suma.1 += mejor.min(antes) * ms.len() as f64;
            }
            if puesto("LMX_WARMLOG") {
                eprintln!("  {kind} {filas}x{cols} x{} for {n}: {:.1} us before, {:.1} us {}", ms.len(), antes * 1e6, mejor.min(antes) * 1e6, match queda { Some(("", _)) => "(no 8-bit program works here)", Some(q) => q.0, None => "(the old one)" });
            }
        }
    }
    Ok(suma)
}

/// ¿Van bien en esta tarjeta los programas de 4 bits?  Con una matriz inventada, la misma en 4 y en 8 bits: tiene que salir igual y no más lento.
///
/// `justo`: los expertos no caben todos en la tarjeta.  Entonces cada mega que dejan libre las matrices es sitio para otro experto, y uno que
/// falta cuesta más que lo que se pueda perder aquí.  (La medida es de microsegundos y baila un 10 %: con la regla de «no más lento», una
/// de cada varias veces ganaban los 8 bits, y el modelo se quedaba con 1200 expertos menos en la tarjeta y a la mitad de velocidad.)
pub fn vale_c4(g: &mut Gpu, justo: bool) -> bool {
    if puesto("LMX_NOMEJOR") || puesto("LMX_NOC4") || g.relays() || !g.dot8 || g.mvi_q == 0 {
        return false;
    }
    prueba_c4(g, if justo { 1.75 } else { 1.1 }).unwrap_or(false)
}

fn prueba_c4(g: &mut Gpu, tanto: f64) -> Result<bool, String> {
    let (filas, cols) = (4096usize, 2048usize);
    let c4: Vec<u8> = (0..filas * cols / 2).map(|i| (i as u32).wrapping_mul(2654435761).rotate_left(9) as u8).collect();
    let v = crate::quant::KVALUES_IQ4NL;
    let mut q8 = vec![0u8; filas * cols];
    for (b, q) in c4.chunks_exact(16).zip(q8.chunks_exact_mut(32)) {
        for i in 0..16 {
            (q[i], q[i + 16]) = (v[(b[i] & 15) as usize] as u8, v[(b[i] >> 4) as usize] as u8);
        }
    }
    let sc: Vec<u8> = (0..filas * cols / 32).flat_map(|i| ((i * 7 % 31) as f32 * 1e-4 - 1e-3).to_le_bytes()).collect();
    let antes = g.vram_used;
    let mut sube = |d: &[u8]| -> Result<u64, String> {
        let (a, b) = g.buffer(d.len() as u64)?;
        g.upload(b, 0, d)?;
        Ok(a)
    };
    let (qa, ca, sa) = (sube(&q8)?, sube(&c4)?, sube(&sc)?);
    let (en8, en4) = (GpuWeight { kind: "mv_q8", qs: qa, sc: sa, rows: filas, cols }, GpuWeight { kind: "mv_c4", qs: ca, sc: sa, rows: filas, cols });
    let b = Banco::abre(g, filas)?;
    let mut bien = g.tiene("mm_c4") || g.add_pipeline("mm_c4", gpu::MM_C4).is_ok();
    let exacto = b.sale(g, &en8, 1)?;
    for n in [1usize, 4, 8] {
        let t8 = b.mide(g, &[en8], n, 4)?;
        let mut mejor: Option<(f64, (&'static str, u32))> = None;
        for p in PROGRAMAS.iter().filter(|p| p.2 == "mv_c4" && p.5 == n) {
            if !bien || !pon(g, p) {
                continue;
            }
            g.mejor_c4.insert(n, (p.0, p.4));
            let sale = b.sale(g, &en4, n)?;
            if !igual(&exacto, &sale[..filas], if n == 1 { 1e-4 } else { 3e-2 }) {
                g.malos.push(p.0);
                continue;
            }
            let t = b.mide(g, &[en4], n, 4)?;
            if mejor.map(|m| t < m.0).unwrap_or(true) {
                mejor = Some((t, (p.0, p.4)));
            }
        }
        if puesto("LMX_WARMLOG") {
            eprintln!("  4-bit weights for {n}: {:.1} us, {:.1} us in 8 bits, {:?}", mejor.map(|m| m.0 * 1e6).unwrap_or(0.0), t8 * 1e6, mejor.map(|m| m.1 .0));
        }
        match mejor {
            Some((t, p)) if t < t8 * tanto || puesto("LMX_C4") => {
                g.mejor_c4.insert(n, p);
            }
            _ => bien = false,
        }
    }
    if bien {
        let (a, c) = (b.sale(g, &en8, MUCHAS)?, b.sale(g, &en4, MUCHAS)?);
        bien = igual(&a, &c, 1e-4);
        if puesto("LMX_WARMLOG") {
            eprintln!("  4-bit weights for {MUCHAS}: {}", if bien { "the same" } else { "NOT the same" });
        }
    }
    b.cierra(g);
    for _ in 0..3 {
        g.suelta_ultimo();
    }
    g.vram_used = antes;
    if !bien {
        g.mejor_c4.clear();
    }
    Ok(bien)
}

struct Sale(*mut u8);
unsafe impl Send for Sale {}
unsafe impl Sync for Sale {}
impl Sale {
    /// (cada hilo pide el suyo, y no se tocan)
    #[allow(clippy::mut_from_ref)]
    unsafe fn trozo(&self, de: usize, n: usize) -> &mut [u8] {
        std::slice::from_raw_parts_mut(self.0.add(de), n)
    }
}

/// Una matriz IQ4_XS, con sus 4 bits: los códigos tal cual (cada 32 pesos, 16 bytes) y una escala cada 32.
pub fn sube_c4(g: &mut Gpu, filas: usize, cols: usize, fila: usize, datos: &[u8]) -> Result<GpuWeight, String> {
    let nsb = cols / 256;
    let mut c = vec![0u8; filas * cols / 2];
    let mut sc = vec![0u8; filas * cols / 32 * 4];
    // (cada hilo, unas cuantas filas)
    let (cp, sp) = (Sale(c.as_mut_ptr()), Sale(sc.as_mut_ptr()));
    let por = 256usize;
    crate::pool::get().run(filas.div_ceil(por), |t| {
        for r in t * por..((t + 1) * por).min(filas) {
            let (c, sc) = unsafe { (cp.trozo(r * nsb * 128, nsb * 128), sp.trozo(r * nsb * 32, nsb * 32)) };
            for sb in 0..nsb {
                let b = &datos[r * fila + sb * 136..r * fila + sb * 136 + 136];
                let d = crate::quant::f16_to_f32(u16::from_le_bytes([b[0], b[1]]));
                let altos = u16::from_le_bytes([b[2], b[3]]);
                c[sb * 128..sb * 128 + 128].copy_from_slice(&b[8..136]);
                for k in 0..8 {
                    let e = (b[4 + k / 2] >> (4 * (k % 2)) & 15) as u16 | (altos >> (2 * k) & 3) << 4;
                    sc[(sb * 8 + k) * 4..(sb * 8 + k) * 4 + 4].copy_from_slice(&(d * (e as i32 - 32) as f32).to_le_bytes());
                }
            }
        }
    });
    let (qa, qb, qo) = g.arena_alloc(c.len() as u64)?;
    g.upload(qb, qo, &c)?;
    let (sa, sb, so) = g.arena_alloc(sc.len() as u64)?;
    g.upload(sb, so, &sc)?;
    Ok(GpuWeight { kind: "mv_c4", qs: qa, sc: sa, rows: filas, cols })
}

/// Lo que sabe hacer la tarjeta con matrices de 16×16×16 en 16 bits.
#[derive(Clone, Copy, Default, Debug)]
pub struct Matrices {
    pub hay: bool,
    pub en32: bool, // (sumando en 32 bits; si no, en 16)
    pub hueco: u32, // (memoria de cada grupo de hilos)
    pub hilos: u32, // (cuántos van juntos)
}

impl Matrices {
    pub fn mira(v: &Vk, pd: vk::PhysicalDevice, ext: bool) -> Matrices {
        let inst = &v.instance;
        let mut m = Matrices::default();
        let mut p11 = vk::PhysicalDeviceVulkan11Properties::default();
        let props = unsafe { inst.get_physical_device_properties(pd) };
        m.hueco = props.limits.max_compute_shared_memory_size;
        if props.api_version >= vk::API_VERSION_1_2 {
            let mut p = vk::PhysicalDeviceProperties2::default().push_next(&mut p11);
            unsafe { inst.get_physical_device_properties2(pd, &mut p) };
            m.hilos = p11.subgroup_size;
        }
        if !ext || cfg!(target_os = "macos") || std::env::var("LMX_NOMATRICES").is_ok() {
            return m;
        }
        let mut f12 = vk::PhysicalDeviceVulkan12Features::default();
        let mut fm = vk::PhysicalDeviceCooperativeMatrixFeaturesKHR::default();
        let mut f = vk::PhysicalDeviceFeatures2::default().push_next(&mut f12).push_next(&mut fm);
        unsafe { inst.get_physical_device_features2(pd, &mut f) };
        if fm.cooperative_matrix != vk::TRUE || f12.shader_float16 != vk::TRUE || f12.vulkan_memory_model != vk::TRUE {
            return m;
        }
        let q = ash::khr::cooperative_matrix::Instance::new(&v._entry, inst);
        let f16 = vk::ComponentTypeKHR::FLOAT16;
        for x in unsafe { q.get_physical_device_cooperative_matrix_properties(pd) }.unwrap_or_default() {
            if std::env::var("LMX_WARMLOG").is_ok() {
                eprintln!("  matrices: {}x{}x{} {}·{}+{}={} s{}", x.m_size, x.n_size, x.k_size, x.a_type.as_raw(), x.b_type.as_raw(), x.c_type.as_raw(), x.result_type.as_raw(), x.scope.as_raw());
            }
            if x.scope == vk::ScopeKHR::SUBGROUP && (x.m_size, x.n_size, x.k_size) == (16, 16, 16) && x.a_type == f16 && x.b_type == f16 && x.c_type == x.result_type {
                m.hay |= x.c_type == f16 || x.c_type == vk::ComponentTypeKHR::FLOAT32;
                m.en32 |= x.c_type == vk::ComponentTypeKHR::FLOAT32;
            }
        }
        m
    }
}
