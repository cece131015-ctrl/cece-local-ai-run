//! 🔁 Turnos de la gráfica y la RAM, token a token (ver `nucleo/src/cocina/turnos.h`).
//!
//! En cada capa se decide quién calcula cada experto: el que está en la VRAM, la gráfica; el que no, o se sube (echando
//! a uno más frío) o lo calcula la CPU a la vez, lo que haga terminar antes a los dos con unos precios fijos.  Y el
//! adivino sube unos pocos de la capa siguiente por adelantado.  Todo con enteros y comparaciones exactas: hace
//! exactamente lo mismo que la versión de C++ (`turnos.cpp`); `nucleo-prueba --turnos` lo comprueba.
#![cfg_attr(not(test), no_std)]

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct CeceTurnoExperto {
    pub e: i32,
    pub hueco: i32,
    pub calor: f32,
    pub bytes: u64,
    pub forzado: i32,
    pub sabe: i32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct CeceTurnoHueco {
    pub capa: i32,
    pub e: i32,
    pub calor: f32,
    pub uso: u64,
    pub bloqueado: i32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct CeceTurnoPrecios {
    pub bus_bytes_ms: u64,
    pub gpu_bytes_ms: u64,
    pub cpu_bytes_ms: u64,
    pub max_subidas: i32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct CeceTurnoAsignacion {
    pub hueco: i32,
    pub subir: i32,
}

const MAX_EXPERTOS: usize = 4096;

/// Nanosegundos que cuesta mover `bytes` a `bytes_ms` bytes por milisegundo.
#[inline]
fn coste(bytes: u64, bytes_ms: u64) -> u64 {
    if bytes_ms == 0 { 0 } else { bytes.wrapping_mul(1_000_000) / bytes_ms }
}

/// El primer hueco libre; si no hay, el más frío (a igual calor, el usado hace más tiempo) de los no bloqueados.
fn elegir_hueco(h: &[CeceTurnoHueco]) -> Option<(usize, bool)> {
    let mut mejor: Option<usize> = None;
    for (i, x) in h.iter().enumerate() {
        if x.bloqueado != 0 {
            continue;
        }
        if x.capa < 0 {
            return Some((i, true));
        }
        mejor = match mejor {
            None => Some(i),
            Some(m) if x.calor < h[m].calor || (x.calor == h[m].calor && x.uso < h[m].uso) => Some(i),
            otro => otro,
        };
    }
    mejor.map(|m| (m, false))
}

fn ocupar(h: &mut CeceTurnoHueco, capa: i32, x: &CeceTurnoExperto) {
    h.capa = capa;
    h.e = x.e;
    h.calor = x.calor;
    h.bloqueado = 1;
}

/// Reparte los expertos de una capa (la lógica, con rebanadas).  Devuelve las subidas que echan a otro.
pub fn repartir(x: &[CeceTurnoExperto], h: &mut [CeceTurnoHueco], capa: i32, p: &CeceTurnoPrecios, s: &mut [CeceTurnoAsignacion]) -> i32 {
    if x.len() > MAX_EXPERTOS || s.len() < x.len() {
        return -1;
    }
    let (mut t_gpu, mut t_cpu) = (0u64, 0u64);
    let mut subidas = 0i32;
    let mut hecho = [true; MAX_EXPERTOS];
    // 1) Los que no pueden ir a la gráfica y los que ya están en ella.
    for (i, e) in x.iter().enumerate() {
        hecho[i] = true;
        s[i] = CeceTurnoAsignacion { hueco: -1, subir: 0 };
        if e.sabe == 0 || e.forzado < 0 {
            t_cpu += coste(e.bytes, p.cpu_bytes_ms);
        } else if e.hueco >= 0 && (e.hueco as usize) < h.len() {
            s[i].hueco = e.hueco;
            h[e.hueco as usize].bloqueado = 1;
            t_gpu += coste(e.bytes, p.gpu_bytes_ms);
        } else {
            hecho[i] = false;
        }
    }
    // 2) Los que faltan, del más caliente al más frío (a igual calor, por número de experto).
    loop {
        let mut k: Option<usize> = None;
        for (i, e) in x.iter().enumerate() {
            if hecho[i] {
                continue;
            }
            k = match k {
                None => Some(i),
                Some(j) if e.calor > x[j].calor || (e.calor == x[j].calor && e.e < x[j].e) => Some(i),
                otro => otro,
            };
        }
        let Some(k) = k else { break };
        hecho[k] = true;
        let e = &x[k];
        let c_cpu = coste(e.bytes, p.cpu_bytes_ms);
        let c_sub = coste(e.bytes, p.bus_bytes_ms) + coste(e.bytes, p.gpu_bytes_ms);
        let elegido = elegir_hueco(h);
        let subir = match elegido {
            Some((_, true)) => true,
            Some(_) if e.forzado > 0 => true,
            Some((v, false)) => {
                subidas < p.max_subidas
                    && e.calor > h[v].calor
                    && core::cmp::max(t_gpu + c_sub, t_cpu) <= core::cmp::max(t_gpu, t_cpu + c_cpu)
            }
            None => false,
        };
        match (subir, elegido) {
            (true, Some((v, libre))) => {
                if !libre {
                    subidas += 1;
                }
                ocupar(&mut h[v], capa, e);
                s[k] = CeceTurnoAsignacion { hueco: v as i32, subir: 1 };
                t_gpu += c_sub;
            }
            _ => t_cpu += c_cpu,
        }
    }
    subidas
}

/// El adivino: `x` en orden de confianza; elige hueco para como mucho `max` de los que no están en la VRAM.
pub fn adelantar(x: &[CeceTurnoExperto], h: &mut [CeceTurnoHueco], capa: i32, max: i32, s: &mut [i32]) -> i32 {
    for (i, e) in x.iter().enumerate() {
        s[i] = -1;
        if e.hueco >= 0 && (e.hueco as usize) < h.len() {
            h[e.hueco as usize].bloqueado = 1;
        }
    }
    let mut hechos = 0;
    for (i, e) in x.iter().enumerate() {
        if hechos >= max {
            break;
        }
        if e.hueco >= 0 || e.sabe == 0 || e.forzado < 0 {
            continue;
        }
        let Some((v, libre)) = elegir_hueco(h) else { continue };
        if !libre && !(e.calor > h[v].calor) {
            continue;
        }
        ocupar(&mut h[v], capa, e);
        s[i] = v as i32;
        hechos += 1;
    }
    hechos
}

/// # Safety
/// Punteros válidos para `n` expertos, `nh` huecos y `n` asignaciones (los de C++ de turnos.h).
#[no_mangle]
pub unsafe extern "C" fn cece_turnos_repartir(
    exps: *const CeceTurnoExperto,
    n: usize,
    huecos: *mut CeceTurnoHueco,
    nh: usize,
    capa: i32,
    precios: *const CeceTurnoPrecios,
    salida: *mut CeceTurnoAsignacion,
) -> i32 {
    if n > MAX_EXPERTOS || precios.is_null() || (n > 0 && (exps.is_null() || salida.is_null())) || (nh > 0 && huecos.is_null()) {
        return -1;
    }
    let x = if n > 0 { core::slice::from_raw_parts(exps, n) } else { &[] };
    let h = if nh > 0 { core::slice::from_raw_parts_mut(huecos, nh) } else { &mut [] };
    let s = if n > 0 { core::slice::from_raw_parts_mut(salida, n) } else { &mut [] };
    repartir(x, h, capa, &*precios, s)
}

/// # Safety
/// Punteros válidos para `n` adivinados, `nh` huecos y `n` salidas.
#[no_mangle]
pub unsafe extern "C" fn cece_turnos_adelantar(
    pred: *const CeceTurnoExperto,
    n: usize,
    huecos: *mut CeceTurnoHueco,
    nh: usize,
    capa: i32,
    max: i32,
    salida: *mut i32,
) -> i32 {
    if (n > 0 && (pred.is_null() || salida.is_null())) || (nh > 0 && huecos.is_null()) {
        return -1;
    }
    let x = if n > 0 { core::slice::from_raw_parts(pred, n) } else { &[] };
    let h = if nh > 0 { core::slice::from_raw_parts_mut(huecos, nh) } else { &mut [] };
    let s = if n > 0 { core::slice::from_raw_parts_mut(salida, n) } else { &mut [] };
    adelantar(x, h, capa, max, s)
}

#[cfg(not(test))]
#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! {
    loop {}
}

/// Sin `std` no hay desenrollado de pánicos (`panic = "abort"`), pero el `core` precompilado aún lo nombra: si el
/// programa de C++ toma de esta biblioteca alguna función auxiliar del compilador (divisiones de 128 bits…), el
/// enlazador pediría este símbolo.  Nunca se llama.
#[cfg(not(test))]
#[no_mangle]
pub extern "C" fn rust_eh_personality() {}

#[cfg(test)]
mod pruebas {
    use super::*;

    fn hueco(capa: i32, e: i32, calor: f32, uso: u64) -> CeceTurnoHueco {
        CeceTurnoHueco { capa, e, calor, uso, bloqueado: 0 }
    }
    fn exp(e: i32, hueco: i32, calor: f32) -> CeceTurnoExperto {
        CeceTurnoExperto { e, hueco, calor, bytes: 2_600_000, forzado: 0, sabe: 1 }
    }
    // PCIe 5.0 x8 (~25 GB/s), VRAM ~8 veces más, CPU de 8 hilos (~21 GB/s).
    const P: CeceTurnoPrecios = CeceTurnoPrecios { bus_bytes_ms: 25_000_000, gpu_bytes_ms: 200_000_000, cpu_bytes_ms: 21_000_000, max_subidas: 8 };

    #[test]
    fn el_que_esta_en_la_vram_lo_hace_la_grafica() {
        let mut h = [hueco(3, 7, 5.0, 1), hueco(0, 1, 1.0, 2)];
        let x = [exp(7, 0, 5.0)];
        let mut s = [CeceTurnoAsignacion::default(); 1];
        assert_eq!(repartir(&x, &mut h, 3, &P, &mut s), 0);
        assert_eq!((s[0].hueco, s[0].subir), (0, 0));
    }

    #[test]
    fn los_huecos_libres_se_llenan() {
        let mut h = [hueco(-1, -1, 0.0, 0); 4];
        let x = [exp(1, -1, 0.0), exp(2, -1, 0.0)];
        let mut s = [CeceTurnoAsignacion::default(); 2];
        repartir(&x, &mut h, 0, &P, &mut s);
        assert!(s.iter().all(|a| a.subir == 1 && a.hueco >= 0));
        assert_ne!(s[0].hueco, s[1].hueco);
    }

    #[test]
    fn reparte_entre_grafica_y_cpu() {
        // VRAM llena de expertos fríos; cuatro calientes que no están: unos se suben y otros los hace la CPU.
        let mut h = [hueco(9, 0, 0.5, 1), hueco(9, 1, 0.5, 2), hueco(9, 2, 0.5, 3), hueco(9, 3, 0.5, 4)];
        let x = [exp(10, -1, 9.0), exp(11, -1, 8.0), exp(12, -1, 7.0), exp(13, -1, 6.0)];
        let mut s = [CeceTurnoAsignacion::default(); 4];
        let subidas = repartir(&x, &mut h, 1, &P, &mut s);
        let en_cpu = s.iter().filter(|a| a.hueco < 0).count();
        assert!(subidas > 0 && en_cpu > 0, "subidas {subidas}, cpu {en_cpu}");
    }

    #[test]
    fn no_echa_a_uno_mas_caliente() {
        let mut h = [hueco(9, 0, 50.0, 1)];
        let x = [exp(10, -1, 1.0)];
        let mut s = [CeceTurnoAsignacion::default(); 1];
        repartir(&x, &mut h, 1, &P, &mut s);
        assert_eq!(s[0].hueco, -1);
    }

    #[test]
    fn el_adivino_sube_pocos_y_no_se_echa_a_si_mismo() {
        let mut h = [hueco(9, 0, 0.1, 1), hueco(9, 1, 0.2, 2), hueco(2, 5, 3.0, 3)];
        let x = [exp(5, 2, 3.0), exp(6, -1, 4.0), exp(7, -1, 2.0), exp(8, -1, 1.0)];
        let mut s = [0i32; 4];
        assert_eq!(adelantar(&x, &mut h, 2, 2, &mut s), 2);
        assert_eq!(s, [-1, 0, 1, -1]);
    }
}
