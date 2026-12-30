// cece_lote.rs - 📚 leer deprisa: las matrices por muchas palabras a la vez (lo añade cmake/fast.cmake al motor de Fast Motor).  Dentro de gmodel.rs.
//
// Al leer, la tarjeta hace casi todo el trabajo en cuatro programas (moe_gu, moe_down, mm y mm_c4).  Hacían las cuentas de una en una, y siempre para 64
// palabras por experto aunque solo le tocaran cinco.  shaders/cece_lote.glsl hace las mismas con las palabras que hay, y con las unidades de matrices de la
// tarjeta si las tiene.  Aquí se prueban al abrir, con pesos del propio modelo: se pone el que dé lo mismo y tarde menos.
//
// Para probar: LMX_NOLOTE=1 deja los de siempre; LMX_NOMATRICES=1, sin las unidades de matrices.
use super::{groups, GpuModel, Push};
use crate::cece_tarjeta::igual;
use crate::gpu::{self, GpuWeight};
use std::sync::Arc;
use std::time::Instant;

const N: usize = 200; // (palabras de la prueba: tres grupos de 64 y uno a medias)
const TOCAN: [usize; 12] = [1, 5, 2, 16, 9, 64, 3, 17, 1, 33, 4, 7]; // (cuántas le tocan a cada experto de la prueba)
/// Por parte: cómo se llama el de siempre, y los que hay para ponerse en su sitio (con las unidades de matrices, y sin ellas).
const PARTES: [(&str, &[u8], &[u8]); 4] = [("moe_gu", gpu::LOTE0_M, gpu::LOTE0_F), ("moe_down", gpu::LOTE1_M, gpu::LOTE1_F), ("mm", gpu::LOTE2_M, gpu::LOTE2_F), ("mm_c4", gpu::LOTE3_M, gpu::LOTE3_F)];

struct Mesa {
    x: u64,
    y: (u64, ash::vk::Buffer),
    pares: usize,
    otros: u64, // (los pares, y detrás lo que pesa cada uno)
    tablas: Vec<(u64, usize)>, // (12 expertos de una capa, y qué capa es)
}

impl GpuModel {
    pub(super) fn pick_lote(&mut self, expertos: bool) -> Result<(), String> {
        let no = |k: &str| std::env::var(k).is_ok();
        if self.g.relays() || no("LMX_NOMEJOR") || no("LMX_NOLOTE") {
            return Ok(()); // (en Mac hay otros programas, hechos para Apple)
        }
        let t0 = Instant::now();
        let (antes, mut cuantos) = (self.g.vram_used, 0);
        let r = self.prepara_lote(expertos, &mut cuantos).and_then(|m| self.elige_lote(&m));
        self.g.submit_wait()?;
        for _ in 0..cuantos {
            self.g.suelta_ultimo();
        }
        self.g.vram_used = antes;
        let que = r?;
        if !que.is_empty() {
            crate::ipc::log("info", format!("reading many words at once: {} (measured in {:.1}s)", que.join(", "), t0.elapsed().as_secs_f64()));
        }
        Ok(())
    }

    fn sube_lote(&mut self, d: &[u32], cuantos: &mut usize) -> Result<u64, String> {
        let (a, b) = self.g.buffer(d.len() as u64 * 4)?;
        *cuantos += 1;
        self.g.upload(b, 0, &d.iter().flat_map(|x| x.to_le_bytes()).collect::<Vec<u8>>())?;
        Ok(a)
    }

    fn prepara_lote(&mut self, expertos: bool, cuantos: &mut usize) -> Result<Mesa, String> {
        let (h, nh) = (self.dm.h, self.dm.h.max(self.dm.ff));
        let ancho = self.w.values().filter(|w| w.cols <= 8192).map(|w| w.cols).max().unwrap_or(h).max(nh);
        let pares: usize = TOCAN.iter().sum();
        let x: Vec<u32> = (0..N.max(pares) * ancho).map(|i| ((((i.wrapping_mul(2654435761) >> 12) & 2047) as f32) * 1e-3 - 1.0).to_bits()).collect();
        let x = self.sube_lote(&x, cuantos)?;
        let alto = self.w.values().filter(|w| w.rows <= 8192).map(|w| w.rows).max().unwrap_or(h);
        let y = self.g.buffer((N * alto).max(pares * nh) as u64 * 4)?;
        *cuantos += 1;
        let otros: Vec<u32> = (0..pares as u32).map(|i| i * 7 % N as u32).chain((0..pares).map(|i| (0.05 + (i % 7) as f32 * 0.03).to_bits())).collect();
        let otros = self.sube_lote(&otros, cuantos)?;
        // Una capa por cada mezcla de formatos que tenga el modelo, con seis expertos suyos en los huecos de la tarjeta (aún vacíos).
        let mut tablas = Vec::new();
        let mut vistos: Vec<[u32; 2]> = Vec::new();
        for l in 0..if expertos { self.exp_kind.len() } else { 0 } {
            let k = self.exp_kind[l];
            if k == [0, 0] || self.dense[l] || vistos.contains(&k) || vistos.len() == 4 {
                continue;
            }
            vistos.push(k);
            let cls = self.layer_class[l];
            let huecos: Vec<_> = self.slots.iter().zip(&self.slot_class).filter(|(_, c)| **c == cls).map(|(s, _)| *s).take(6.min(self.dm.ne)).collect();
            if huecos.is_empty() {
                continue;
            }
            let cpu = Arc::clone(&self.cpu);
            for (e, (_, buf, off)) in huecos.iter().enumerate() {
                let d = cpu.expert_bytes(l, e).concat();
                self.g.upload(*buf, *off, &d)?;
            }
            let [gs, us, _] = self.exp_sizes[l];
            let (mut tab, mut va) = (Vec::new(), 0);
            for (i, n) in TOCAN.iter().enumerate() {
                let e = i % huecos.len();
                let a = huecos[e].0;
                for p in [a, a + gs as u64, a + (gs + us) as u64] {
                    tab.extend_from_slice(&[p as u32, (p >> 32) as u32]);
                }
                tab.extend_from_slice(&[va as u32, *n as u32 | (e as u32) << 16]);
                va += n;
            }
            tablas.push((self.sube_lote(&tab, cuantos)?, l));
        }
        Ok(Mesa { x, y, pares, otros, tablas })
    }

    /// Hace la parte `p` una vez (la capa o la matriz número `i`) y dice cuántos números salen.
    fn haz_lote(&mut self, m: &Mesa, p: usize, i: usize, ms: &[GpuWeight]) -> usize {
        let (h, ff) = (self.dm.h, self.dm.ff);
        let sale = if p < 2 {
            let (tab, l) = m.tablas[i];
            let ([kg, kd], act, lne) = (self.exp_kind[l], self.act_mode(), (l * self.dm.ne) as u32);
            let hay = TOCAN.len() as u32;
            if p == 0 {
                let a = Push::new().addr(tab).addr(m.x).addr(m.otros).addr(m.y.0).u32(h as u32).u32(ff as u32).addr(self.grid).u32(kg).addr(self.ebias).u32(act).u32(lne);
                self.g.dispatch2("moe_gu", &a, groups(ff, 64), hay);
                m.pares * ff
            } else {
                let a = Push::new().addr(tab).addr(m.x).addr(m.y.0).addr(m.otros + 4 * m.pares as u64).u32(ff as u32).u32(h as u32).addr(self.grid).u32(kd).addr(self.ebias).u32(act).u32(lne);
                self.g.dispatch2("moe_down", &a, groups(h, 64), hay);
                m.pares * h
            }
        } else {
            gpu::mm_tiled(&mut self.g, &ms[i], m.x, m.y.0, N, ms[i].cols, ms[i].rows, false);
            N * ms[i].rows
        };
        self.g.barrier();
        sale
    }

    fn sale_lote(&mut self, m: &Mesa, p: usize, i: usize, ms: &[GpuWeight]) -> Result<Vec<f32>, String> {
        let n = self.haz_lote(m, p, i, ms);
        self.g.download_f32(m.y.1, 0, n)
    }

    fn mide_lote(&mut self, m: &Mesa, p: usize, casos: usize, ms: &[GpuWeight]) -> Result<f64, String> {
        let (mut t, mut veces) = (f64::MAX, casos);
        for _ in 0..4 {
            let t0 = Instant::now();
            for v in 0..veces {
                self.haz_lote(m, p, v % casos, ms);
            }
            self.g.submit_wait()?;
            t = t.min(t0.elapsed().as_secs_f64() / veces as f64);
            if t * veces as f64 > 0.02 {
                break; // (en una gráfica lenta, con una vez se ve)
            }
            veces = ((4e-3 / t.max(1e-9)) as usize).clamp(1, 8).next_multiple_of(casos);
        }
        Ok(t)
    }

    fn elige_lote(&mut self, m: &Mesa) -> Result<Vec<String>, String> {
        let mat = self.g.matrices;
        let con = mat.hay && mat.en32 && matches!(mat.hilos, 16 | 32 | 64) && mat.hueco >= 16384;
        let mut que = Vec::new();
        for (p, (nombre, con_ellas, sin_ellas)) in PARTES.iter().enumerate() {
            // Una matriz de cada formato que tenga el modelo: la más grande.
            let mut ms: Vec<GpuWeight> = Vec::new();
            if p >= 2 {
                for w in self.w.values().filter(|w| (w.kind == "mv_c4") == (p == 3) && matches!(w.kind, "mv_c4" | "mv_q8" | "mv_bf16" | "mv_f32" | "mv_q4k") && w.cols % 32 == 0 && w.cols <= 8192 && (16..=8192).contains(&w.rows)) {
                    match ms.iter_mut().find(|o| o.kind == w.kind) {
                        Some(o) if (o.rows * o.cols, o.qs) < (w.rows * w.cols, w.qs) => *o = *w,
                        Some(_) => {}
                        None => ms.push(*w),
                    }
                }
            }
            let casos = if p < 2 { m.tablas.len() } else { ms.len() };
            let Some(viejo) = self.g.cual(nombre).filter(|_| casos > 0) else { continue };
            // (si todos los expertos están en el mismo formato, un programa solo para él)
            let mut formatos: Vec<u32> = self.exp_kind.iter().filter(|k| **k != [0, 0]).map(|k| k[p.min(1)]).collect();
            formatos.dedup();
            let formato = if p < 2 && formatos.len() == 1 { formatos[0] } else { 255 };
            let bueno: Vec<Vec<f32>> = (0..casos).map(|i| self.sale_lote(m, p, i, &ms)).collect::<Result<_, _>>()?;
            let antes = self.mide_lote(m, p, casos, &ms)?;
            let mut mejor = (antes * 0.97, viejo, "");
            for (spv, tanto, como) in [(con_ellas, 4e-3f32, "matrix units"), (sin_ellas, 1e-4, "only the words there are")] {
                if como == "matrix units" && !con || mejor.2 == "matrix units" {
                    continue;
                }
                if self.g.cambia_pipeline(nombre, spv, &[(0, formato), (1, 64 / mat.hilos.max(1))]).is_err() {
                    continue;
                }
                let mut vale = true;
                for (i, b) in bueno.iter().enumerate() {
                    vale = vale && igual(b, &self.sale_lote(m, p, i, &ms)?, tanto);
                }
                let t = if vale { self.mide_lote(m, p, casos, &ms)? } else { f64::MAX };
                if std::env::var("LMX_WARMLOG").is_ok() {
                    eprintln!("  {nombre} ({casos} kinds, format {formato}), {como}: {:.0} us, {:.0} us before", t * 1e6, antes * 1e6);
                }
                if t < mejor.0 {
                    mejor = (t, self.g.cual(nombre).unwrap_or(viejo), como);
                }
            }
            self.g.pon_pipeline(nombre, mejor.1);
            if !mejor.2.is_empty() {
                que.push(format!("{nombre} {:.1}x faster ({})", antes / mejor.0.max(1e-9), mejor.2));
            }
        }
        Ok(que)
    }
}
