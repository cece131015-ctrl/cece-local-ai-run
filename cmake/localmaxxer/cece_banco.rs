// cece_banco.rs - ⏱️ banco de pruebas de los programas de la tarjeta (solo en el motor suelto de medir: cargo --features banco).
//
//   cece-localmaxxer --bench <archivo>
//
// El archivo trae los programas y los casos, uno por línea:
//   spv <nombre> <base64>
//   caso <filas> <columnas> <nombre> : <programa> <gx> <gy> <argumento>… [; <programa> …]
// Argumentos: @r pesos sin comprimir · @q pesos de 8 bits · @s sus escalas (una cada 32) · @c los mismos pesos en 4 bits · @x los números · @i los números en 8 bits ·
// @d sus escalas · @e las sumas · @y donde sale · @t sitio para lo que haga falta · @m ocho expertos (IQ2_XS) · @g la rejilla · 123 · f0.5.  El primero de cada forma es el que vale para comparar.
use crate::gpu::{Gpu, Push};
use std::collections::HashMap;
use std::time::Instant;

fn base64(s: &str) -> Vec<u8> {
    let (mut v, mut n, mut b) = (Vec::with_capacity(s.len() * 3 / 4), 0u32, 0);
    for c in s.bytes() {
        let x = match c {
            b'A'..=b'Z' => c - b'A',
            b'a'..=b'z' => c - b'a' + 26,
            b'0'..=b'9' => c - b'0' + 52,
            b'+' => 62,
            b'/' => 63,
            _ => continue,
        };
        n = n << 6 | x as u32;
        b += 6;
        if b >= 8 {
            b -= 8;
            v.push((n >> b) as u8);
        }
    }
    v
}

pub fn principal(ruta: &str) -> Result<(), String> {
    let texto = std::fs::read_to_string(ruta).map_err(|e| format!("{ruta}: {e}"))?;
    let gpu = crate::hw::probe().primary_gpu().map(|g| g.index).ok_or("no card")?;
    let mut g = Gpu::new(gpu)?;
    let vueltas = std::env::var("BANCO_VUELTAS").ok().and_then(|v| v.parse::<usize>().ok()).unwrap_or(24);
    let casos: Vec<&str> = texto.lines().filter_map(|l| l.strip_prefix("caso ")).collect();
    for l in texto.lines().filter_map(|l| l.strip_prefix("spv ")) {
        let (n, b) = l.split_once(' ').ok_or("spv: name and data")?;
        g.add_pipeline(Box::leak(n.to_string().into_boxed_str()), &base64(b))?;
    }
    let n = casos.iter().map(|c| c.split(' ').take(2).map(|x| x.parse::<usize>().unwrap_or(0)).product::<usize>()).max().unwrap_or(0).max(std::env::var("BANCO_PESOS").ok().and_then(|v| v.parse::<usize>().ok()).unwrap_or(256 << 20));
    let mut az = 12345u32;
    let mut azar = || {
        az = az.wrapping_mul(1664525).wrapping_add(1013904223);
        az >> 16
    };
    let v = crate::quant::KVALUES_IQ4NL;
    // Los mismos pesos, en 8 y en 4 bits (cada 32: 16 bytes, con el 0 y el 16 en el primero).
    let mut c4 = vec![0u8; n / 2];
    c4.iter_mut().for_each(|b| *b = azar() as u8);
    let mut q8 = vec![0u8; n];
    for (b, q) in c4.chunks_exact(16).zip(q8.chunks_exact_mut(32)) {
        for i in 0..16 {
            q[i] = v[(b[i] & 15) as usize] as u8;
            q[i + 16] = v[(b[i] >> 4) as usize] as u8;
        }
    }
    let sc: Vec<u8> = (0..n / 32).flat_map(|_| ((azar() % 1000) as f32 * 1e-6 - 5e-4).to_le_bytes()).collect();
    let xs: Vec<f32> = (0..8 * 8192).map(|_| (azar() % 2001) as f32 * 1e-3 - 1.0).collect();
    let mut sitio: HashMap<&str, u64> = HashMap::new();
    let mut sube = |g: &mut Gpu, k: &'static str, d: &[u8]| -> Result<(), String> {
        let (a, b) = g.buffer(d.len() as u64)?;
        g.upload(b, 0, d)?;
        sitio.insert(k, a);
        Ok(())
    };
    sube(&mut g, "@q", &q8)?;
    sube(&mut g, "@c", &c4)?;
    sube(&mut g, "@s", &sc)?;
    sube(&mut g, "@x", &xs.iter().flat_map(|x| x.to_le_bytes()).collect::<Vec<u8>>())?;
    drop((q8, c4, sc));
    sitio.insert("@r", sitio["@s"]); // (pesos sin comprimir: valen esos mismos números)
    for (k, t) in [("@i", 1 << 20), ("@d", 1 << 20), ("@e", 1 << 20), ("@t", 64 << 20)] {
        let a = g.buffer(t)?.0;
        sitio.insert(k, a);
    }
    // Expertos IQ2_XS inventados (gate y up de 512x2048, down de 2048x512): ocho distintos en cada vuelta.
    let uno = 3 * 512 * 592;
    if texto.contains("@m") {
        let cuantos = 8 * vueltas.min(24);
        let mut d = vec![0u8; uno * cuantos];
        d.chunks_exact_mut(2).for_each(|b| b.copy_from_slice(&(azar() as u16).to_le_bytes()));
        d.chunks_exact_mut(74).for_each(|b| b[1] = 0x10 + (b[1] & 7));
        let (a, b) = g.buffer(d.len() as u64 + 256)?;
        g.upload(b, 0, &d)?;
        let mut tabla: Vec<u32> = Vec::new();
        for e in 0..cuantos {
            for parte in 0..3 {
                let p = a + (e * uno + parte * uno / 3) as u64;
                tabla.extend_from_slice(&[p as u32, (p >> 32) as u32]);
            }
            tabla.extend_from_slice(&[e as u32, 0.125f32.to_bits()]);
        }
        let mut rejilla = vec![0u32; 4356];
        for (i, v) in crate::iqgrid::IQ2XS_GRID.iter().enumerate() {
            (rejilla[512 + 2 * i], rejilla[513 + 2 * i]) = (*v as u32, (*v >> 32) as u32);
        }
        for (k, v) in [("@m", tabla), ("@g", rejilla)] {
            let (a, b) = g.buffer(v.len() as u64 * 4)?;
            g.upload(b, 0, &v.iter().flat_map(|x| x.to_le_bytes()).collect::<Vec<u8>>())?;
            sitio.insert(k, a);
        }
    }
    let (ya, yb) = g.buffer(8 * 300_000 * 4)?;
    sitio.insert("@y", ya);
    println!("{} · {} casos", g.name, casos.len());
    let mut bueno: HashMap<(usize, usize), Vec<f32>> = HashMap::new();
    for c in casos {
        let (que, como) = c.split_once(" : ").ok_or("caso: what : how")?;
        let q: Vec<&str> = que.splitn(3, ' ').collect();
        let (filas, cols) = (q[0].parse::<usize>().map_err(|e| e.to_string())?, q[1].parse::<usize>().map_err(|e| e.to_string())?);
        // Cada vuelta con otro trozo de los pesos: si no, estarían ya en la caché de la tarjeta, y en un modelo de verdad no lo están.
        let trozos = (n / (filas * cols)).max(1);
        let mut pasos = Vec::new();
        for v in 0..vueltas {
            let off = (v % trozos * filas * cols) as u64;
            for p in como.split(';') {
                let t: Vec<&str> = p.split_whitespace().collect();
                let num = |s: &str| s.parse::<u32>().map_err(|e| format!("{s}: {e}"));
                let mut push = Push::new();
                for a in &t[3..] {
                    push = match a.as_bytes()[0] {
                        b'@' => push.addr(*sitio.get(a).ok_or("what is that address?")? + match *a { "@q" => off, "@c" => off / 2, "@s" => off / 8, "@m" => (v % 24 * 8 * 32) as u64, "@r" => off * 4 % (n / 8 - filas * cols * 4 + 1).max(1) as u64 / (filas * cols * 4) as u64 * (filas * cols * 4) as u64, _ => 0 }),
                        b'f' => push.f32(a[1..].parse().map_err(|_| "f?")?),
                        _ => push.u32(num(a)?),
                    };
                }
                pasos.push((t[0].to_string(), num(t[1])?, num(t[2])?, push));
            }
        }
        g.fill_zero(yb, 8 * 300_000 * 4);
        g.submit_wait()?;
        let mut mejor = f64::MAX;
        let mut todo = Vec::new();
        for _ in 0..9 {
            let t0 = Instant::now();
            for (n, gx, gy, p) in &pasos {
                g.dispatch2(n, p, *gx, *gy);
                g.barrier();
            }
            g.submit_wait()?;
            todo.push(t0.elapsed().as_secs_f64() / vueltas as f64);
            mejor = mejor.min(todo[todo.len() - 1]);
        }
        todo.sort_by(f64::total_cmp);
        let y = g.download_f32(yb, 0, filas)?;
        let b = bueno.entry((filas, cols)).or_insert_with(|| y.clone());
        let tam = b.iter().fold(0f32, |m, v| m.max(v.abs()));
        let mal = b.iter().zip(&y).fold(0f32, |m, (a, b)| m.max((a - b).abs())) / tam.max(1e-9);
        println!("{filas:>6}x{cols:<5} {:<28} {:>8.1} us  (normal {:.1})  {:>5.0} GB/s en q8  error {mal:.1e}", q.get(2).unwrap_or(&""), mejor * 1e6, todo[4] * 1e6, (filas * cols) as f64 * 1.125 / mejor / 1e9);
    }
    Ok(())
}
