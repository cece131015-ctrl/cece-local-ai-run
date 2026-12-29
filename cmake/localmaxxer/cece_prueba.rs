// cece_prueba.rs - 🩺 «cece-gigant maxxer --check --model X»: los mismos expertos calculados en la gráfica, en la CPU y peso a peso, comparados
// y medidos.  Es para comprobar en una gráfica de verdad lo que Cece le ha añadido a LocalMaxxer (cada parte de un experto con su formato,
// Q2_K y Q3_K, y las cuentas de cece_cpu.rs).  Se hace antes de usar el modelo, así que no estropea nada.
use super::*;
use crate::{pool, quant};

impl GpuModel {
    /// Lo que tendría que salir: los pesos abiertos uno a uno, sin redondear x.
    fn peso_a_peso(&self, l: usize, m: &[f32], idx: &[usize], w: &[f32]) -> Vec<f32> {
        let (h, ff, cpu) = (self.dm.h, self.dm.ff, &self.cpu);
        let ty = cpu.expert_types(l);
        let mut y = vec![0f32; h];
        for (&e, &w) in idx.iter().zip(w) {
            let partes = cpu.expert_bytes(l, e);
            let mv = |p: usize, x: &[f32], filas: usize| -> Vec<f32> {
                let (b, n) = (partes[p], x.len());
                let largo = b.len() / filas;
                let sal: Vec<Mutex<f32>> = (0..filas).map(|_| Mutex::new(0.0)).collect();
                pool::get().run(filas.div_ceil(32), |k| {
                    let mut v = vec![0f32; n];
                    for r in k * 32..(k * 32 + 32).min(filas) {
                        quant::dequantize(ty[p], &b[r * largo..(r + 1) * largo], n, &mut v).expect("dequantize");
                        *sal[r].lock().unwrap() = v.iter().zip(x).map(|(a, b)| *a as f64 * *b as f64).sum::<f64>() as f32;
                    }
                });
                sal.into_iter().map(|s| s.into_inner().unwrap()).collect()
            };
            let (g, u) = (mv(0, m, ff), mv(1, m, ff));
            let mid: Vec<f32> = g.iter().zip(&u).map(|(g, u)| cpu.act(*g, *u)).collect();
            y.iter_mut().zip(mv(2, &mid, h)).for_each(|(y, v)| *y += w * v);
        }
        y
    }

    fn leer(&mut self, b: vk::Buffer, n: usize) -> Result<Vec<f32>, String> {
        self.g.barrier();
        self.g.copy(b, 0, self.hout.1, 0, (n * 4) as u64);
        self.g.submit_wait()?;
        Ok(unsafe { std::slice::from_raw_parts(self.hout.2 as *const f32, n) }.to_vec())
    }

    /// Una línea por cada mezcla de formatos que tenga el modelo, y si todo ha salido igual.
    pub fn comparar(&mut self) -> Result<(Vec<String>, bool), String> {
        let (h, ne, nu) = (self.dm.h, self.dm.ne, self.dm.nu);
        let cpu = Arc::clone(&self.cpu);
        let mut lineas = Vec::new();
        let mut bien = true;
        if !self.exp_ok {
            return Ok((vec!["this model's experts can't go in the graphics card: the CPU computes all of them".into()], false));
        }
        let (lam, usos) = (std::mem::replace(&mut self.lam, 0.0), self.counts.clone());
        let mut azar = 0x9E37_79B9_7F4A_7C15u64;
        let mut az = || {
            azar ^= azar << 13;
            azar ^= azar >> 7;
            azar ^= azar << 17;
            (azar % 20001) as f32 / 10000.0 - 1.0
        };
        let mut vistos: Vec<[u32; 2]> = Vec::new();
        for l in 0..self.exp_kind.len() {
            let k = self.exp_kind[l];
            if self.dense[l] || vistos.contains(&k) {
                continue;
            }
            vistos.push(k);
            // La mitad de los expertos de la capa (hasta 32), en la gráfica
            let clase = self.layer_class[l];
            let sitios: Vec<usize> = (0..self.slots.len()).filter(|&s| self.slot_class[s] == clase && self.owner[s].is_none()).take((ne / 2).min(32)).collect();
            if sitios.is_empty() {
                lineas.push(format!("layer {l}: no room in the graphics card for its experts"));
                continue;
            }
            for (i, &s) in sitios.iter().enumerate() {
                let (_, buf, off) = self.slots[s];
                let todo: Vec<u8> = cpu.expert_bytes(l, 2 * i).concat();
                self.g.upload(buf, off, &todo)?;
                self.owner[s] = Some(l * ne + 2 * i);
                self.set_slot(l * ne + 2 * i, Some(s));
            }
            let peor = |a: &[f32], b: &[f32]| {
                let mayor = b.iter().fold(1e-20f32, |m, v| m.max(v.abs()));
                let d = a.iter().zip(b).fold(0f32, |m, (x, y)| m.max((x - y).abs()));
                if a.iter().all(|v| v.is_finite()) { d / mayor } else { f32::INFINITY }
            };
            let f32s = |v: &[f32]| -> Vec<u8> { v.iter().flat_map(|x| x.to_le_bytes()).collect() };
            // 1) De uno en uno: los dos núcleos de la gráfica, y la CPU
            let cuantos = nu.min(sitios.len());
            let x: Vec<f32> = (0..h).map(|_| az()).collect();
            let idx: Vec<usize> = (0..cuantos).map(|i| 2 * i).collect();
            let w: Vec<f32> = (0..cuantos).map(|i| 0.05 + 0.1 * i as f32).collect();
            let hits: Vec<(usize, f32)> = (0..cuantos).map(|i| (sitios[i], w[i])).collect();
            let bueno = self.peso_a_peso(l, &x, &idx, &w);
            let (m, yh) = (self.s("m"), self.s("yh"));
            self.g.upload(m.b, 0, &f32s(&x))?;
            let antes = self.moe_x.clone();
            self.moe_x.resize(self.exp_kind.len(), false);
            let (mut d_gpu, mut t_gpu) = (0f32, f64::MAX);
            for nuevo in [false, true] {
                self.moe_x[l] = nuevo;
                for vez in 0..4 {
                    let t = Instant::now();
                    self.experts_gpu(l, &hits, m.a, yh);
                    let sale = self.leer(yh.b, h)?;
                    if vez == 0 {
                        d_gpu = d_gpu.max(peor(&sale, &bueno));
                    }
                    t_gpu = t_gpu.min(t.elapsed().as_secs_f64());
                }
            }
            self.moe_x = antes;
            let mut t_cpu = f64::MAX;
            let mut sale = Vec::new();
            for _ in 0..4 {
                let t = Instant::now();
                sale = cpu.experts_weighted(l, &x, &idx, &w);
                t_cpu = t_cpu.min(t.elapsed().as_secs_f64());
            }
            let d_cpu = peor(&sale, &bueno);
            // 2) Varias palabras a la vez, repartidas entre la gráfica y la CPU
            let mut d_lote = 0f32;
            for (n, quita) in [(3usize, false), (12, false), (3, true)] {
                if quita {
                    // (y sin ninguno en la gráfica)
                    for (i, &s) in sitios.iter().enumerate() {
                        self.owner[s] = None;
                        self.set_slot(l * ne + 2 * i, None);
                    }
                }
                let xs: Vec<f32> = (0..n * h).map(|_| az()).collect();
                let puntos: Vec<f32> = (0..n * ne).map(|_| az() * 3.0).collect();
                let mut bueno = Vec::with_capacity(n * h);
                for t in 0..n {
                    let (i, w) = cpu.route(l, &puntos[t * ne..(t + 1) * ne]);
                    bueno.extend(self.peso_a_peso(l, &xs[t * h..(t + 1) * h], &i, &w));
                }
                let (sg, sh, y) = (self.s("sg"), self.s("sh"), self.s("y"));
                self.g.upload(m.b, 0, &f32s(&xs))?;
                self.g.upload(sg.b, 0, &vec![0u8; n * 4])?;
                self.g.upload(sh.b, 0, &vec![0u8; n * h * 4])?;
                self.moe_batch(l, n, &xs, &puntos)?;
                let sale = self.leer(y.b, n * h)?;
                d_lote = d_lote.max(peor(&sale, &bueno));
            }
            // (la CPU redondea x a 8 bits, como llama.cpp: por eso no sale clavado)
            let ok = d_gpu < 2e-3 && d_cpu < 0.05 && d_lote < 0.05;
            bien &= ok;
            let tipos: Vec<&str> = cpu.expert_types(l).iter().map(|t| crate::gguf::type_info(*t).map(|t| t.0).unwrap_or("?")).collect();
            lineas.push(format!(
                "{} layer {l}, gate {} · up {} · down {}: difference {d_gpu:.1e} on the card, {d_cpu:.1e} on the CPU, {d_lote:.1e} in batches · {:.3} ms on the card and {:.3} ms on the CPU per expert",
                if ok { "ok " } else { "BAD" }, tipos[0], tipos[1], tipos[2], t_gpu * 1e3 / cuantos as f64, t_cpu * 1e3 / cuantos as f64
            ));
        }
        self.lam = lam;
        self.counts = usos;
        Ok((lineas, bien))
    }

    /// Leer de golpe, proponer varias palabras y volver atrás tienen que dejar lo mismo que ir palabra a palabra.  Y cuánto tarda cada cosa.
    pub fn comparar_pasadas(&mut self) -> Result<(Vec<String>, bool), String> {
        const N: usize = 40;
        let vocab = self.cpu.cfg.vocab as u32;
        let t: Vec<u32> = (0..N as u32 + 8).map(|i| (i * i * 7919 + i * 31 + 17) % vocab.min(20000)).collect();
        let lejos = |a: &[f32], b: &[f32]| {
            let (lo, hi) = b.iter().fold((f32::MAX, f32::MIN), |(l, h), v| (l.min(*v), h.max(*v)));
            let d = a.iter().zip(b).fold(0f32, |m, (x, y)| m.max((x - y).abs()));
            if a.iter().all(|v| v.is_finite()) { d / (hi - lo).max(1e-9) } else { f32::INFINITY }
        };
        let (lam, usos, cuidado) = (std::mem::replace(&mut self.lam, 0.0), self.counts.clone(), std::mem::replace(&mut self.careful, true));
        // Palabra a palabra: lo bueno
        let mut s = self.session()?;
        let mut bueno = Vec::new();
        let t0 = Instant::now();
        for x in &t {
            bueno.push(self.forward_batch(&mut s, &[*x], true)?.ok_or("no logits")?);
        }
        let una = t0.elapsed().as_secs_f64() / t.len() as f64;
        let mut lineas = vec![format!("one word, layer by layer: {:.2} ms", una * 1e3)];
        let mut bien = true;
        let mut vuelta = true;
        // (de golpe redondea a 8 bits, y un experto que casi empata puede cambiar: por eso no es clavado)
        let mut mira = |que: &str, d: f32, seg: f64, lineas: &mut Vec<String>| {
            let ok = d < 0.15;
            bien &= ok;
            lineas.push(format!("{} {que}: difference {d:.1e} · {:.2} ms", if ok { "ok " } else { "BAD" }, seg * 1e3));
        };
        if self.zs.is_some() {
            // (la otra forma: todo en un envío, y la gráfica espera a la CPU dentro.  Si la CPU llega tarde, por leer del SSD, se empieza otra vez)
            self.careful = false;
            for vez in 1..=5 {
                let mut s = self.session()?;
                let (mut d, mut tarde, t0) = (0f32, false, Instant::now());
                for (i, x) in t.iter().enumerate() {
                    match self.forward_batch(&mut s, &[*x], true) {
                        Err(e) if e == LATE => {
                            tarde = true;
                            break;
                        }
                        r => d += lejos(&r?.ok_or("no logits")?, &bueno[i]) / t.len() as f32, // (la media: la peor de 48 depende de la suerte)
                    }
                    if let Some(z) = self.zs.as_mut() {
                        z.cool = 0;
                    }
                }
                if !tarde {
                    mira("one word, in one go", d, t0.elapsed().as_secs_f64() / t.len() as f64, &mut lineas);
                    break;
                }
                if vez == 5 {
                    lineas.push("one word, in one go: the CPU was always late (not enough free RAM)".into());
                }
            }
            self.careful = true;
        }
        let mut s = self.session()?;
        let t0 = Instant::now();
        let r = self.forward_batch(&mut s, &t[..N], true)?.ok_or("no logits")?;
        mira("40 words read at once", lejos(&r, &bueno[N - 1]), t0.elapsed().as_secs_f64(), &mut lineas);
        let mut s = self.session()?;
        let mut r = Vec::new();
        let t0 = Instant::now();
        for c in t[..N].chunks(8) {
            r = self.forward_batch(&mut s, c, true)?.ok_or("no logits")?;
        }
        mira("8 words read at once", lejos(&r, &bueno[N - 1]), t0.elapsed().as_secs_f64() / (N / 8) as f64, &mut lineas);
        if self.sc.get("out").is_none() || !self.leave_trail() {
            lineas.push("proposing words: off".into());
        } else {
            // Lo que salga después no puede depender de lo que se propuso y se rechazó.  Para que se vea, sin mandar a la gráfica los expertos que
            // piden varias palabras a la vez: calculan sin redondear a 8 bits, y el resultado cambiaría un poco según las palabras de al lado.
            let aparte = self.stream.take();
            let igual = |a: &[f32], b: &[f32]| lejos(a, b) < 0.01;
            let antes = s.clone();
            let limpio = self.forward_batch(&mut s, &t[N..N + 3], true)?.ok_or("no logits")?;
            for n in [2usize, 4, 8] {
                self.follow_trail()?;
                s = antes.clone();
                let t0 = Instant::now();
                let r = self.forward_verify(&mut s, &t[N..N + n], false)?;
                let seg = t0.elapsed().as_secs_f64();
                let v = r.len() / n;
                let d = (0..n).fold(0f32, |m, i| m.max(lejos(&r[i * v..(i + 1) * v], &bueno[N + i])));
                mira(&format!("{n} words proposed at once"), d, seg, &mut lineas);
            }
            self.follow_trail()?;
            s = antes.clone();
            let r = self.forward_batch(&mut s, &t[N..N + 3], true)?.ok_or("no logits")?;
            let atras = igual(&r, &limpio);
            let mut sale = Vec::new();
            for malas in [[t[1], t[2]], [t[5], t[9]]] {
                self.follow_trail()?;
                s = antes.clone();
                self.forward_verify(&mut s, &[t[N], malas[0], malas[1]], false)?;
                self.rollback_to_first(&mut s, &antes, t[N])?;
                sale.push(self.forward_batch(&mut s, &t[N + 1..N + 2], true)?.ok_or("no logits")?);
            }
            let una = igual(&sale[0], &sale[1]);
            for (que, ok) in [("going back after a wrong proposal", atras), ("keeping only the first word", una)] {
                lineas.push(format!("{} {que}", if ok { "ok " } else { "BAD" }));
            }
            vuelta = atras && una;
            self.stream = aparte;
        }
        (self.lam, self.counts, self.careful) = (lam, usos, cuidado);
        Ok((lineas, bien && vuelta))
    }
}
