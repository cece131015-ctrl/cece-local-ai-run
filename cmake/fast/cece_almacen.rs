// cece_almacen.rs - 📦 los expertos que no están en la tarjeta, en una RAM propia (lo añade cmake/fast.cmake al motor de Fast Motor).
//
// El motor lee el modelo como un archivo proyectado en memoria: si un experto no está en la RAM, lo trae el sistema a trozos de 4 a 64 KB, de uno en
// uno, y el sistema decide qué tira.  Con un modelo que no cabe, en un PC de 16 GB, se iban ahí 8 a 19 ms por palabra.  Aquí:
//   · los expertos se leen enteros y varios a la vez, directos del SSD (sin pasar por la caché del sistema): décimas de milésima cada uno;
//   · se guardan los que más se usan, y primero se tiran los que ya están en la tarjeta;
//   · se usa la RAM que esté libre, y se devuelve en cuanto otro programa la necesita.
//
// Cada tensor de expertos tiene reservado su hueco de direcciones, con la misma alineación que en el archivo; solo ocupan RAM las páginas de los
// expertos que hay.  Una página de la frontera entre dos expertos vale para los dos, y tiene siempre lo que hay en el archivo.
use std::fs::File;
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::Mutex;

const PAG: usize = 4096;
const PIDE: usize = 1100 << 20; // (lo que se deja libre para los demás programas)
const DEVUELVE: usize = 700 << 20; // (si queda menos, se devuelve)
const MINIMO: usize = 384 << 20; // (aunque no sobre RAM: lo que se está usando ahora mismo)

/// Los hilos que leen: duermen mientras no hay nada que leer.
fn lectores() -> &'static crate::pool::Pool {
    static L: std::sync::OnceLock<crate::pool::Pool> = std::sync::OnceLock::new();
    L.get_or_init(|| crate::pool::Pool::keen(std::env::var("LMX_LECTORES").ok().and_then(|v| v.parse().ok()).unwrap_or(12), std::time::Duration::from_micros(std::env::var("LMX_LEC_US").ok().and_then(|v| v.parse().ok()).unwrap_or(0))))
}

/// De cuánto en cuánto se lee: si falta poco, en trozos pequeños, que entre todos los hilos llegan antes.  (LMX_TROZO_KB: para probar)
fn trozo(total: usize) -> usize {
    static T: std::sync::OnceLock<Option<usize>> = std::sync::OnceLock::new();
    let t = T.get_or_init(|| std::env::var("LMX_TROZO_KB").ok().and_then(|v| v.parse::<usize>().ok()).map(|k| (k.max(4) << 10).next_multiple_of(PAG)));
    t.unwrap_or(if total < 4 << 20 { 128 << 10 } else { 512 << 10 })
}

/// (hasta el final del archivo, si se acaba antes: la última página del modelo puede no estar entera)
fn lee_entero(f: &File, de: u64, b: &mut [u8]) -> bool {
    let mut n = 0;
    while n < b.len() {
        match crate::os::lee_en(f, de + n as u64, &mut b[n..]) {
            Ok(0) => return n > 0,
            Ok(k) => n += k,
            Err(_) => return false,
        }
    }
    true
}

/// Que el sistema vaya trayendo estos trozos del archivo proyectado: cada hilo pide el suyo.
pub fn pide(trozos: &[(usize, usize)]) {
    lectores().run(trozos.len(), |i| crate::os::prefetch(&[unsafe { std::slice::from_raw_parts(trozos[i].0 as *const u8, trozos[i].1) }]));
}

/// 💨 Los pesos que van a la tarjeta al abrir, traídos del disco por delante de quien los sube (si no, se leen a trozos según se tocan).
pub struct Delante {
    van: std::sync::Arc<AtomicU64>,
}

impl Delante {
    /// `trozos`: los bytes del modelo, en el orden en que se van a usar.  `de_quien` los mantiene vivos.
    pub fn empieza<T: Send + 'static>(trozos: Vec<(usize, usize)>, de_quien: T) -> Delante {
        const LLEVA: u64 = 384 << 20; // (cuánto se adelanta: que no se tire lo que aún no se ha usado)
        let van = std::sync::Arc::new(AtomicU64::new(0));
        let v = std::sync::Arc::clone(&van);
        std::thread::spawn(move || {
            let _vivo = de_quien;
            let mut puestos = 0u64;
            const TANDA: usize = 48 << 20;
            const TROZO: usize = 2 << 20;
            for (p, n) in trozos {
                for o in (0..n).step_by(TANDA) {
                    while puestos > v.load(Ordering::Acquire).saturating_add(LLEVA) {
                        std::thread::sleep(std::time::Duration::from_micros(500));
                    }
                    if v.load(Ordering::Acquire) == u64::MAX {
                        return;
                    }
                    let c = (n - o).min(TANDA);
                    // (cada hilo pide un trozo: pidiéndolo todo desde uno, 1 GB por segundo; así, casi 4)
                    pide(&(0..c).step_by(TROZO).map(|a| (p + o + a, TROZO.min(c - a))).collect::<Vec<_>>());
                    puestos += c as u64;
                }
            }
        });
        Delante { van }
    }

    pub fn hecho(&self, n: usize) {
        self.van.fetch_add(n as u64, Ordering::AcqRel);
    }
}

impl Drop for Delante {
    fn drop(&mut self) {
        self.van.store(u64::MAX, Ordering::Release);
    }
}

/// Un tensor de expertos: en qué archivo, dónde empieza, y cuánto ocupa cada experto.
pub struct Sitio {
    pub archivo: usize,
    pub desde: u64,
    pub cada: usize,
}

struct Parte {
    archivo: usize,
    pagina: u64,   // (posición en el archivo de la primera página)
    hueco: usize,  // (dónde empieza en la reserva)
    dentro: usize, // (el primer byte del tensor, dentro de esa página)
    cada: usize,
}

struct Estado {
    bytes: usize,
    tope: usize,
    victimas: Vec<usize>,
    turno: u32,
    soltado: std::time::Instant,
}

pub struct Almacen {
    ne: usize,
    partes: Vec<[Parte; 3]>, // (por capa; «cada» 0: esa capa no tiene expertos)
    base: *mut u8,
    total: usize,
    archivos: Vec<File>,
    rutas: Vec<PathBuf>,
    sueltos: Vec<Mutex<Vec<File>>>, // (Windows: abiertos otra vez, uno por hilo que lee)
    mapas: Vec<(usize, usize)>, // (el modelo proyectado en memoria: dónde y cuánto)
    hay: Vec<AtomicBool>,
    e: Mutex<Estado>,
    max: Option<usize>, // (LMX_RAM_MB: para probar con menos)
    pub leidos: AtomicU64,
    pub tardan: [AtomicU64; 4], // (µs: esperar turno, tirar, pedir memoria y leer)
}

unsafe impl Send for Almacen {}
unsafe impl Sync for Almacen {}

impl Almacen {
    pub fn abre(rutas: &[PathBuf], mapas: Vec<(usize, usize)>, sitios: Vec<Option<[Sitio; 3]>>, ne: usize) -> Result<Almacen, String> {
        if sitios.iter().flatten().flatten().any(|s| s.cada < PAG) {
            return Err("the experts are smaller than a page".into()); // (una página sería de más de dos)
        }
        let mut total = 0usize;
        let mut partes = Vec::with_capacity(sitios.len());
        for s in sitios {
            let nada = || Sitio { archivo: 0, desde: 0, cada: 0 };
            partes.push(s.unwrap_or_else(|| [nada(), nada(), nada()]).map(|s| {
                let dentro = (s.desde % PAG as u64) as usize;
                let p = Parte { archivo: s.archivo, pagina: s.desde - dentro as u64, hueco: total, dentro, cada: s.cada };
                if s.cada > 0 {
                    total += (dentro + s.cada * ne).next_multiple_of(PAG) + 16 * PAG; // (y un hueco: que no se junten las lecturas de dos tensores)
                }
                p
            }));
        }
        if total == 0 {
            return Err("no experts".into());
        }
        let archivos = rutas.iter().map(|r| if cfg!(windows) { File::open(r) } else { crate::os::open_wide(r) }).collect::<Result<Vec<_>, _>>().map_err(|e| e.to_string())?;
        let base = memoria::reserva(total).ok_or("no address space")?;
        let hay = (0..partes.len() * ne).map(|_| AtomicBool::new(false)).collect();
        Ok(Almacen { ne, partes, base, total, archivos, rutas: rutas.to_vec(), sueltos: rutas.iter().map(|_| Mutex::new(Vec::new())).collect(), mapas, hay, e: Mutex::new(Estado { bytes: 0, tope: 0, victimas: Vec::new(), turno: 0, soltado: std::time::Instant::now() - std::time::Duration::from_secs(1) }), max: std::env::var("LMX_RAM_MB").ok().and_then(|v| v.parse::<usize>().ok()).map(|v| v << 20), leidos: AtomicU64::new(0), tardan: Default::default() })
    }

    pub fn hay(&self, k: usize) -> bool {
        self.hay[k].load(Ordering::Acquire)
    }

    /// Las tres partes de un experto, si está.  Valen hasta la próxima vez que se llame a trae() desde el mismo hilo.
    pub fn bytes(&self, k: usize) -> Option<[&[u8]; 3]> {
        if !self.hay(k) {
            return None;
        }
        let e = k % self.ne;
        Some(std::array::from_fn(|i| {
            let p = &self.partes[k / self.ne][i];
            unsafe { std::slice::from_raw_parts(self.base.add(p.hueco + p.dentro + e * p.cada), p.cada) }
        }))
    }

    fn cuanto(&self, k: usize) -> usize {
        self.partes[k / self.ne].iter().map(|p| p.cada).sum()
    }

    /// Las páginas de una parte de un experto: (desde, hasta) dentro del hueco de su tensor.
    fn paginas(p: &Parte, e: usize) -> (usize, usize) {
        let a = p.dentro + e * p.cada;
        (a / PAG * PAG, (a + p.cada).next_multiple_of(PAG))
    }

    fn tira(&self, k: usize) {
        self.hay[k].store(false, Ordering::Release);
        let (l, e) = (k / self.ne, k % self.ne);
        for p in &self.partes[l] {
            let (mut a, mut b) = Self::paginas(p, e);
            // (la página que comparte con el vecino se queda si el vecino está)
            if e > 0 && self.hay(k - 1) && Self::paginas(p, e - 1).1 > a {
                a += PAG;
            }
            if e + 1 < self.ne && self.hay(k + 1) && Self::paginas(p, e + 1).0 < b {
                b -= PAG;
            }
            if b > a {
                unsafe { memoria::suelta(self.base.add(p.hueco + a), b - a) };
            }
        }
    }

    /// Cuánta RAM puede usar ahora mismo.
    fn ajusta(&self, s: &mut Estado) {
        let Some(mut m) = crate::os::memory_status() else { return };
        if (m.avail as usize) < PIDE && s.soltado.elapsed().as_millis() > 700 {
            // (lo que quede en la memoria de este programa del archivo del modelo: ya no hace falta, y cuenta como ocupado)
            let mapas: Vec<&[u8]> = self.mapas.iter().map(|m| unsafe { std::slice::from_raw_parts(m.0 as *const u8, m.1) }).collect();
            crate::os::release(&mapas);
            s.soltado = std::time::Instant::now();
            m = crate::os::memory_status().unwrap_or(m);
        }
        let libre = m.avail as usize;
        if libre < DEVUELVE {
            s.tope = s.bytes.saturating_sub(PIDE - libre);
        } else if libre > PIDE {
            s.tope = s.tope.max(s.bytes + (libre - PIDE));
        }
        s.tope = self.max.map(|m| s.tope.min(m)).unwrap_or(s.tope.max(MINIMO));
    }

    fn elige_victimas(&self, s: &mut Estado, nota: &dyn Fn(usize) -> f32) {
        let mut v: Vec<(f32, usize)> = (0..self.hay.len()).filter(|&k| self.hay(k)).map(|k| (nota(k), k)).collect();
        let n = v.len().min(96);
        if n < v.len() {
            v.select_nth_unstable_by(n, |a, b| a.0.total_cmp(&b.0));
            v.truncate(n);
        }
        v.sort_unstable_by(|a, b| b.0.total_cmp(&a.0)); // (la peor, la última: se saca con pop)
        s.victimas = v.into_iter().map(|x| x.1).collect();
    }

    /// Que estén en la RAM estos expertos.  `nota`: cuánto se usa cada uno (los de la tarjeta, por debajo de cero).  Los que no quepan se
    /// quedan sin traer, y se leen como siempre.
    pub fn trae(&self, ks: &[usize], nota: &dyn Fn(usize) -> f32) {
        if ks.iter().all(|&k| self.hay(k)) {
            return;
        }
        let t = std::time::Instant::now();
        let mut s = self.e.lock().unwrap_or_else(|e| e.into_inner());
        self.tarda(0, t);
        s.turno = s.turno.wrapping_add(1);
        if s.turno % 16 == 1 {
            self.ajusta(&mut s);
        }
        let mut faltan: Vec<usize> = ks.iter().copied().filter(|&k| !self.hay(k) && self.cuanto(k) > 0).collect();
        faltan.sort_unstable();
        faltan.dedup();
        let pide: usize = faltan.iter().map(|&k| self.cuanto(k)).sum();
        let t = std::time::Instant::now();
        self.recorta(&mut s, pide, ks, nota);
        self.tarda(1, t);
        self.lee(&mut s, &faltan);
    }

    fn tarda(&self, que: usize, desde: std::time::Instant) {
        self.tardan[que].fetch_add(desde.elapsed().as_micros() as u64, Ordering::Relaxed);
    }

    /// En qué se fue el tiempo desde la última vez, en milésimas (para el registro).
    pub fn tardo(&self) -> String {
        let t: Vec<f64> = self.tardan.iter().map(|x| x.swap(0, Ordering::Relaxed) as f64 / 1e3).collect();
        format!("wait {:.0} ms, make room {:.0}, memory {:.0}, read {:.0}", t[0], t[1], t[2], t[3])
    }

    /// De vez en cuando, aunque no falte ninguno: si otro programa necesita la RAM, se le devuelve.
    pub fn repasa(&self, nota: &dyn Fn(usize) -> f32) {
        let mut s = self.e.lock().unwrap_or_else(|e| e.into_inner());
        self.ajusta(&mut s);
        self.recorta(&mut s, 0, &[], nota);
    }

    /// Tira los que menos se usan (menos `ks`) hasta que quepan `pide` bytes más.
    fn recorta(&self, s: &mut Estado, pide: usize, ks: &[usize], nota: &dyn Fn(usize) -> f32) {
        while s.bytes + pide > s.tope {
            let Some(k) = s.victimas.pop() else {
                self.elige_victimas(s, nota);
                if s.victimas.iter().all(|k| ks.contains(k)) {
                    break;
                }
                continue;
            };
            if self.hay(k) && !ks.contains(&k) {
                self.tira(k);
                s.bytes -= self.cuanto(k);
            }
        }
    }

    /// Trae uno de antemano, solo si sobra sitio.  false: ya no cabe más.
    pub fn precarga(&self, ks: &[usize]) -> bool {
        let mut s = self.e.lock().unwrap_or_else(|e| e.into_inner());
        self.ajusta(&mut s);
        let faltan: Vec<usize> = ks.iter().copied().filter(|&k| !self.hay(k) && self.cuanto(k) > 0).collect();
        let pide: usize = faltan.iter().map(|&k| self.cuanto(k)).sum();
        if s.bytes + pide > s.tope {
            return false;
        }
        self.lee(&mut s, &faltan);
        true
    }

    fn lee(&self, s: &mut Estado, faltan: &[usize]) {
        let mut trozos: Vec<(usize, u64, usize, usize)> = Vec::new(); // (archivo, dónde en él, dónde en la reserva, cuánto)
        let mut van = Vec::new();
        let t = std::time::Instant::now();
        for &k in faltan {
            let cuanto = self.cuanto(k);
            if s.bytes + cuanto > s.tope {
                break;
            }
            let (l, e) = (k / self.ne, k % self.ne);
            let bien = self.partes[l].iter().all(|p| {
                let (a, b) = Self::paginas(p, e);
                unsafe { memoria::usa(self.base.add(p.hueco + a), b - a) }
            });
            if !bien {
                s.tope = s.bytes; // (el sistema no da más)
                break;
            }
            for p in &self.partes[l] {
                let (a, b) = Self::paginas(p, e);
                trozos.push((p.archivo, p.pagina + a as u64, p.hueco + a, b - a));
            }
            s.bytes += cuanto;
            van.push(k);
        }
        // Los vecinos, de una vez (y así ninguna página se lee dos veces a la vez).
        trozos.sort_unstable_by_key(|t| t.2);
        let mut juntos: Vec<(usize, u64, usize, usize)> = Vec::with_capacity(trozos.len());
        for t in trozos {
            match juntos.last_mut() {
                Some(u) if t.2 <= u.2 + u.3 => u.3 = u.3.max(t.2 + t.3 - u.2),
                _ => juntos.push(t),
            }
        }
        self.tarda(2, t);
        let t = std::time::Instant::now();
        let mut bien = true;
        let trozo = trozo(juntos.iter().map(|t| t.3).sum());
        for i in 0..self.archivos.len() {
            let lista: Vec<(u64, usize, usize)> = juntos.iter().filter(|t| t.0 == i).flat_map(|t| (0..t.3).step_by(trozo).map(|o| (t.1 + o as u64, t.2 + o, (t.3 - o).min(trozo)))).collect();
            if !lista.is_empty() {
                bien &= self.lee_a_la_vez(i, &lista);
                self.leidos.fetch_add(lista.iter().map(|x| x.2 as u64).sum(), Ordering::Relaxed);
            }
        }
        self.tarda(3, t);
        for k in van {
            if bien {
                self.hay[k].store(true, Ordering::Release);
            } else {
                self.hay[k].store(true, Ordering::Release);
                self.tira(k);
                s.bytes -= self.cuanto(k);
            }
        }
    }

    /// 💨 Cada lectura en un hilo, y en Windows pasando por la caché del sistema.  Directas del disco serían lo suyo, pero este mismo programa tiene el archivo
    /// proyectado en memoria, y entonces Windows las hace de una en una, se pidan como se pidan: 0,8 GB por segundo de un SSD que así da 3,5.
    fn lee_a_la_vez(&self, i: usize, lista: &[(u64, usize, usize)]) -> bool {
        if !cfg!(any(windows, test)) {
            return crate::os::read_spans(&self.archivos[i], lista, unsafe { std::slice::from_raw_parts_mut(self.base, self.total) }).is_ok(); // (ya van así)
        }
        let (bien, base) = (AtomicBool::new(true), self.base as usize);
        lectores().run(lista.len(), |j| {
            let (de, a, n) = lista[j];
            // (son trozos distintos de la reserva: ver «juntos»)
            let b = unsafe { std::slice::from_raw_parts_mut((base + a) as *mut u8, n) };
            // (un archivo abierto por hilo: por el mismo, irían también de uno en uno)
            let mio = self.sueltos[i].lock().unwrap_or_else(|e| e.into_inner()).pop();
            let f = mio.map(Ok).unwrap_or_else(|| File::open(&self.rutas[i]));
            match f {
                Ok(f) => {
                    if !lee_entero(&f, de, b) {
                        bien.store(false, Ordering::Relaxed);
                    }
                    self.sueltos[i].lock().unwrap_or_else(|e| e.into_inner()).push(f);
                }
                Err(_) => bien.store(false, Ordering::Relaxed),
            }
        });
        bien.load(Ordering::Relaxed)
    }

    /// (expertos, GB) que hay ahora.
    pub fn cuantos(&self) -> (usize, f64) {
        (self.hay.iter().filter(|h| h.load(Ordering::Relaxed)).count(), self.e.lock().unwrap_or_else(|e| e.into_inner()).bytes as f64 / 1e9)
    }
}

impl Drop for Almacen {
    fn drop(&mut self) {
        unsafe { memoria::devuelve(self.base, self.total) };
    }
}

#[cfg(windows)]
mod memoria {
    use std::ffi::c_void;
    #[link(name = "kernel32")]
    extern "system" {
        fn VirtualAlloc(p: *mut c_void, n: usize, tipo: u32, protege: u32) -> *mut c_void;
        fn VirtualFree(p: *mut c_void, n: usize, tipo: u32) -> i32;
    }
    pub fn reserva(n: usize) -> Option<*mut u8> {
        let p = unsafe { VirtualAlloc(std::ptr::null_mut(), n, 0x2000, 0x04) } as *mut u8; // MEM_RESERVE, PAGE_READWRITE
        (!p.is_null()).then_some(p)
    }
    pub unsafe fn usa(p: *mut u8, n: usize) -> bool {
        !VirtualAlloc(p as *mut c_void, n, 0x1000, 0x04).is_null() // MEM_COMMIT
    }
    pub unsafe fn suelta(p: *mut u8, n: usize) {
        VirtualFree(p as *mut c_void, n, 0x4000); // MEM_DECOMMIT
    }
    pub unsafe fn devuelve(p: *mut u8, _n: usize) {
        VirtualFree(p as *mut c_void, 0, 0x8000); // MEM_RELEASE
    }
}

#[cfg(not(windows))]
mod memoria {
    use std::ffi::c_void;
    extern "C" {
        fn mmap(p: *mut c_void, n: usize, prot: i32, flags: i32, fd: i32, off: i64) -> *mut c_void;
        fn munmap(p: *mut c_void, n: usize) -> i32;
        fn madvise(p: *mut c_void, n: usize, que: i32) -> i32;
    }
    const ANONIMA: i32 = if cfg!(target_os = "macos") { 0x1000 | 0x40 } else { 0x20 | 0x4000 }; // (MAP_ANONYMOUS | MAP_NORESERVE)
    pub fn reserva(n: usize) -> Option<*mut u8> {
        let p = unsafe { mmap(std::ptr::null_mut(), n, 3, 2 | ANONIMA, -1, 0) };
        (p as isize != -1).then_some(p as *mut u8)
    }
    pub unsafe fn usa(_p: *mut u8, _n: usize) -> bool {
        true
    }
    pub unsafe fn suelta(p: *mut u8, n: usize) {
        madvise(p as *mut c_void, n, 4); // MADV_DONTNEED
    }
    pub unsafe fn devuelve(p: *mut u8, n: usize) {
        munmap(p as *mut c_void, n);
    }
}

#[cfg(test)]
mod pruebas {
    use super::*;

    #[test]
    fn cece_el_almacen_da_lo_que_hay_en_el_archivo() {
        // Dos capas de 16 expertos con partes que no acaban en una página, en un archivo de números al azar.
        let ruta = std::env::temp_dir().join(format!("cece-almacen-{}", std::process::id()));
        let n = 16 * (2 * (7000 + 7000 + 9100)) + 5000;
        let datos: Vec<u8> = (0..n as u32).map(|i| (i.wrapping_mul(2654435761) >> 21) as u8).collect();
        std::fs::write(&ruta, &datos).unwrap();
        let cada = [7000usize, 7000, 9100];
        let mut desde = 1234u64;
        let mut donde = Vec::new();
        let sitios: Vec<Option<[Sitio; 3]>> = (0..2)
            .map(|_| {
                Some(cada.map(|c| {
                    let s = Sitio { archivo: 0, desde, cada: c };
                    donde.push((desde as usize, c));
                    desde += (c * 16) as u64;
                    s
                }))
            })
            .collect();
        let a = Almacen::abre(&[ruta.clone()], Vec::new(), sitios, 16).unwrap();
        let fijo = |t: usize| {
            let mut s = a.e.lock().unwrap();
            s.tope = t;
            s.turno = 1; // (que no mire la RAM de este equipo)
        };
        let igual = |k: usize| {
            let b = a.bytes(k).unwrap();
            for i in 0..3 {
                let (d, c) = donde[k / 16 * 3 + i];
                assert_eq!(b[i], &datos[d + k % 16 * c..d + (k % 16 + 1) * c], "experto {k}, parte {i}");
            }
        };
        let uno = 23100;
        fijo(10 * uno);
        let nota = |k: usize| k as f32;
        a.trae(&[3, 4, 5, 20], &nota);
        [3, 4, 5, 20].iter().for_each(|&k| igual(k));
        assert!(a.bytes(6).is_none());
        // Al tirar uno, sus vecinos siguen bien (comparten página), y nunca se pasa del tope.
        let mut x = 7u32;
        for _ in 0..400 {
            x = x.wrapping_mul(1664525).wrapping_add(1013904223);
            let ks: Vec<usize> = (0..1 + x as usize % 5).map(|i| (x >> (5 * i)) as usize % 32).collect();
            fijo((6 + x as usize % 7) * uno);
            a.trae(&ks, &|k| ((k as u32).wrapping_mul(x) % 100) as f32);
            ks.iter().for_each(|&k| igual(k));
            let hay: Vec<usize> = (0..32).filter(|&k| a.hay(k)).collect();
            hay.iter().for_each(|&k| igual(k));
            let cuantos = a.cuantos().0;
            let mut s = a.e.lock().unwrap();
            assert_eq!(cuantos * uno, s.bytes);
            a.recorta(&mut s, 0, &[], &nota);
            drop(s);
            let cuantos = a.cuantos().0;
            let s = a.e.lock().unwrap();
            assert_eq!(cuantos * uno, s.bytes);
            assert!(s.bytes <= s.tope);
        }
        // Si no cabe, no se trae (y quien lo pide lo lee como siempre).
        fijo(2 * uno);
        a.trae(&[1, 9, 17, 25, 30], &nota);
        assert!(a.cuantos().0 <= 2);
        drop(a);
        let _ = std::fs::remove_file(ruta);
    }
}
