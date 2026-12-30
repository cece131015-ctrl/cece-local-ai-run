// cece_leido.rs - 📌 lo que el modelo ya ha leído no se vuelve a leer.  Dentro de runtime.rs (fast.patch).
//
// Leer cuesta: con los expertos en la RAM, cada mil palabras son varios segundos, y un agente empieza cada charla con dos mil de instrucciones que
// son siempre las mismas.  La tarjeta solo tiene a la vez una conversación, así que aquí se guarda en el disco (en el SSD: décimas de segundo):
//   · «i-…»: cómo queda el modelo tras leer las instrucciones fijas.  Vale para todas las charlas, también al volver a abrir Cece.
//   · «c-CHARLA»: cómo queda una charla al dejarla por otra, o cuando lleva un rato parada.  Una por charla; Cece la borra con ella.
// Solo vale si lo que hay que leer empieza EXACTAMENTE por lo mismo, así que las respuestas son las que serían.
use super::{Engine, GpuState};
use std::fs;
use std::io::{BufReader, Read, Write};
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant, SystemTime};

const MARCA: &[u8; 8] = b"CECELEE1";
const GANA: usize = 64; // (por menos no compensa ir al disco)
const VALE: usize = 256; // (una charla con menos que leer que esto no se guarda)
const DE_CHARLA: u64 = 1500 << 20; // (más grande, no)
const EN_TOTAL: u64 = 4 << 30;
const FIJAS: usize = 8;
const CHARLAS: usize = 12;

struct Uno {
    f: PathBuf,
    ids: Vec<u32>,
    uso: SystemTime,
    bytes: u64,
}

pub struct Libro {
    dir: PathBuf,
    unos: Vec<Uno>,
    charla: String,                                // (la que tiene la tarjeta; vacío: no se guarda)
    fijas: usize,                                  // (cuántas de sus palabras son las instrucciones)
    entera: bool,                                  // (su última respuesta se reconocerá al volver a mandarla; si no, se guarda hasta antes de ella)
    dichos: Vec<(String, Vec<(u64, Vec<u32>)>)>,   // (de cada charla, cada respuesta tal como la escribió: así se reconoce al volver)
    ultimo: Instant,
}

static LIBRO: Mutex<Option<Libro>> = Mutex::new(None);

/// Lo que se va a pedir: las palabras, cuántas son instrucciones fijas, de qué charla, y si es un recado (el título, las notas): al acabar se
/// vuelve a donde estaba la charla.
pub struct Peticion<'a> {
    pub ids: &'a [u32],
    pub base: usize,
    pub charla: &'a str,
    pub recado: bool,
}

struct Suma<T> {
    de: T,
    h: u64,
}
impl<T> Suma<T> {
    fn mete(&mut self, b: &[u8]) {
        // (de 8 en 8; cada trozo, también lo que mide)
        self.h = super::mix(self.h, b.len() as u64);
        for c in b.chunks(8) {
            let mut w = [0u8; 8];
            w[..c.len()].copy_from_slice(c);
            self.h = super::mix(self.h, u64::from_le_bytes(w));
        }
    }
}
const TROZO: usize = 1 << 20;
/// Junta lo que se escribe en trozos iguales: la suma no depende de cómo llegue.
struct Escribe {
    s: Suma<fs::File>,
    b: Vec<u8>,
}
impl Write for Escribe {
    fn write(&mut self, x: &[u8]) -> std::io::Result<usize> {
        let n = x.len().min(TROZO - self.b.len());
        self.b.extend_from_slice(&x[..n]);
        if self.b.len() == TROZO {
            self.flush()?;
        }
        Ok(n)
    }
    fn flush(&mut self) -> std::io::Result<()> {
        if !self.b.is_empty() {
            self.s.mete(&self.b);
            self.s.de.write_all(&self.b)?;
            self.b.clear();
        }
        Ok(())
    }
}
struct Lee {
    s: Suma<fs::File>,
    b: Vec<u8>,
    en: usize,
    quedan: u64,
}
impl Read for Lee {
    fn read(&mut self, x: &mut [u8]) -> std::io::Result<usize> {
        if self.en == self.b.len() {
            let n = self.quedan.min(TROZO as u64) as usize;
            if n == 0 {
                return Ok(0);
            }
            self.b.resize(n, 0);
            self.s.de.read_exact(&mut self.b)?;
            self.s.mete(&self.b);
            self.quedan -= n as u64;
            self.en = 0;
        }
        let n = x.len().min(self.b.len() - self.en);
        x[..n].copy_from_slice(&self.b[self.en..self.en + n]);
        self.en += n;
        Ok(n)
    }
}

fn n32(r: &mut dyn Read) -> Result<u32, String> {
    let mut b = [0u8; 4];
    r.read_exact(&mut b).map_err(|e| e.to_string())?;
    Ok(u32::from_le_bytes(b))
}
fn n64(r: &mut dyn Read) -> Result<u64, String> {
    Ok(n32(r)? as u64 | (n32(r)? as u64) << 32)
}
fn lista(r: &mut dyn Read, tope: usize) -> Result<Vec<u32>, String> {
    let n = n32(r)? as usize;
    if n > tope {
        return Err("damaged".into());
    }
    let mut b = vec![0u8; n * 4];
    r.read_exact(&mut b).map_err(|e| e.to_string())?;
    Ok(b.chunks_exact(4).map(|c| u32::from_le_bytes([c[0], c[1], c[2], c[3]])).collect())
}
fn pon(o: &mut Vec<u8>, v: &[u32]) {
    o.extend_from_slice(&(v.len() as u32).to_le_bytes());
    v.iter().for_each(|x| o.extend_from_slice(&x.to_le_bytes()));
}

struct Cabeza {
    forma: u64,
    h: (u32, u32),
    ids: Vec<u32>,
    dichos: Vec<(u64, Vec<u32>)>,
    datos: u64,
}
/// La cabeza de un archivo: qué se había leído (sin traer lo demás).
fn cabeza(r: &mut dyn Read) -> Result<Cabeza, String> {
    let mut m = [0u8; 8];
    r.read_exact(&mut m).map_err(|e| e.to_string())?;
    if &m != MARCA {
        return Err("it's from another version".into());
    }
    let forma = n64(r)?;
    let h = (n32(r)?, n32(r)?);
    let ids = lista(r, 1 << 21)?;
    let mut dichos = Vec::new();
    for _ in 0..n32(r)?.min(100_000) {
        dichos.push((n64(r)?, lista(r, 1 << 20)?));
    }
    Ok(Cabeza { forma, h, ids, dichos, datos: n64(r)? })
}

fn forma(st: &GpuState, n: usize) -> u64 {
    st.model.shape(n).into_iter().fold(7, super::mix)
}

fn nombre_vale(c: &str) -> bool {
    !c.is_empty() && c.len() <= 120 && c.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-' || b == b'_' || b == b'.')
}

impl Libro {
    fn mejor(&self, ids: &[u32]) -> Option<usize> {
        (0..self.unos.len()).filter(|&i| self.unos[i].ids.len() < ids.len() && ids.starts_with(&self.unos[i].ids)).max_by_key(|&i| self.unos[i].ids.len())
    }

    fn quita(&mut self, i: usize) {
        let _ = fs::remove_file(&self.unos[i].f);
        self.unos.remove(i);
    }

    fn dichos_de(&mut self, charla: &str) -> &mut Vec<(u64, Vec<u32>)> {
        let i = match self.dichos.iter().position(|d| d.0 == charla) {
            Some(i) => i,
            None => {
                self.dichos.push((charla.to_string(), Vec::new()));
                self.dichos.len() - 1
            }
        };
        &mut self.dichos[i].1
    }

    /// Guarda lo que tiene ahora la tarjeta.
    fn guarda(&mut self, st: &mut GpuState, nombre: &str, dichos: &[(u64, Vec<u32>)]) -> Result<(), String> {
        let (s, ids) = st.live.clone().ok_or("there's nothing to keep")?;
        let bytes = st.model.pesa(s.pos);
        if !st.model.se_guarda() || s.pos != ids.len() || bytes > DE_CHARLA {
            return Ok(());
        }
        let t0 = Instant::now();
        let f = self.dir.join(nombre);
        let tmp = self.dir.join(format!("{nombre}.tmp"));
        let mut o = MARCA.to_vec();
        o.extend_from_slice(&forma(st, s.pos).to_le_bytes());
        let (h1, h2) = crate::gmodel::GpuModel::ultimas(&s);
        o.extend_from_slice(&h1.to_le_bytes());
        o.extend_from_slice(&h2.to_le_bytes());
        pon(&mut o, &ids);
        o.extend_from_slice(&(dichos.len() as u32).to_le_bytes());
        for (k, v) in dichos {
            o.extend_from_slice(&k.to_le_bytes());
            pon(&mut o, v);
        }
        o.extend_from_slice(&bytes.to_le_bytes());
        let r = (|| -> Result<(), String> {
            let mut a = fs::File::create(&tmp).map_err(|e| e.to_string())?;
            a.write_all(&o).map_err(|e| e.to_string())?;
            let mut w = Escribe { s: Suma { de: a, h: 1 }, b: Vec::with_capacity(TROZO) };
            st.model.escribe(&s, &mut w)?;
            w.flush().map_err(|e| e.to_string())?;
            let suma = w.s.h;
            w.s.de.write_all(&suma.to_le_bytes()).map_err(|e| e.to_string())?;
            drop(w);
            fs::rename(&tmp, &f).map_err(|e| e.to_string())
        })();
        if let Err(e) = r {
            let _ = fs::remove_file(&tmp);
            return Err(e);
        }
        self.unos.retain(|u| u.f != f);
        crate::ipc::log("info", format!("kept {} words already read ({:.0} MB in {:.2}s)", ids.len(), bytes as f64 / 1e6, t0.elapsed().as_secs_f64()));
        self.unos.push(Uno { f, ids, uso: SystemTime::now(), bytes });
        self.limpia();
        Ok(())
    }

    fn limpia(&mut self) {
        for (cual, tope) in [("i-", FIJAS), ("c-", CHARLAS)] {
            loop {
                let de = |u: &Uno| u.f.file_name().and_then(|n| n.to_str()).is_some_and(|n| n.starts_with(cual));
                let n = self.unos.iter().filter(|u| de(u)).count();
                let total: u64 = self.unos.iter().map(|u| u.bytes).sum();
                if n <= tope && (total <= EN_TOTAL || cual == "i-" || n <= 1) {
                    break;
                }
                let Some(v) = (0..self.unos.len()).filter(|&i| de(&self.unos[i])).min_by_key(|&i| self.unos[i].uso) else { break };
                self.quita(v);
            }
        }
    }

    fn trae(&mut self, st: &mut GpuState, i: usize) -> Result<(), String> {
        let t0 = Instant::now();
        let mut a = fs::File::open(&self.unos[i].f).map_err(|e| e.to_string())?;
        let (c, donde) = {
            let mut r = Contado { de: BufReader::new(&a), n: 0 };
            let c = cabeza(&mut r)?;
            (c, r.n)
        };
        if c.forma != forma(st, c.ids.len()) || c.datos == 0 {
            return Err("it's from another setting".into());
        }
        std::io::Seek::seek(&mut a, std::io::SeekFrom::Start(donde)).map_err(|e| e.to_string())?;
        (st.live, st.snap, st.base, st.trail) = (None, None, None, None);
        let mut r = Lee { s: Suma { de: a, h: 1 }, b: Vec::new(), en: 0, quedan: c.datos };
        let s = st.model.lee_estado(&mut r, c.ids.len(), c.h.0, c.h.1)?;
        let suma = r.s.h;
        if r.quedan != 0 || r.en != r.b.len() || n64(&mut r.s.de)? != suma {
            return Err("damaged".into());
        }
        crate::ipc::log("info", format!("{} words were already read (brought in {:.2}s)", c.ids.len(), t0.elapsed().as_secs_f64()));
        st.live = Some((s, c.ids));
        self.unos[i].uso = SystemTime::now();
        let _ = fs::File::options().append(true).open(&self.unos[i].f).and_then(|f| f.set_modified(SystemTime::now()));
        Ok(())
    }

    /// La charla de la tarjeta, al disco, si tiene bastante que no esté ya.
    fn guarda_charla(&mut self, st: &mut GpuState) {
        if self.charla.is_empty() || st.live.is_none() {
            return;
        }
        if let (false, Some(foto)) = (self.entera, st.snap.clone()) {
            st.trail = None;
            st.live = st.model.restore().is_ok().then_some(foto);
        }
        let Some((_, c)) = &st.live else { return };
        if c.len() < self.fijas + VALE {
            return;
        }
        let nombre = format!("c-{}.bin", self.charla);
        let ya = self.unos.iter().filter(|u| c.starts_with(&u.ids)).map(|u| u.ids.len()).max().unwrap_or(0);
        if c.len() < ya + VALE {
            return;
        }
        let charla = self.charla.clone();
        let dichos = self.dichos_de(&charla).clone();
        if let Err(e) = self.guarda(st, &nombre, &dichos) {
            crate::ipc::log("info", format!("this chat wasn't kept: {e}"));
        }
    }
}

struct Contado<R> {
    de: R,
    n: u64,
}
impl<R: Read> Read for Contado<R> {
    fn read(&mut self, b: &mut [u8]) -> std::io::Result<usize> {
        let n = self.de.read(b)?;
        self.n += n as u64;
        Ok(n)
    }
}

/// Dónde se guarda.  `sello`: el modelo y todo lo que cambia lo que guarda (cada uno, su carpeta).
pub fn abre(e: &Engine, raiz: &Path, sello: &str) {
    let dir = raiz.join(sello);
    if fs::create_dir_all(&dir).is_err() {
        return;
    }
    let mut unos = Vec::new();
    let mut dichos = Vec::new();
    for x in fs::read_dir(&dir).into_iter().flatten().flatten() {
        let f = x.path();
        let nombre = x.file_name().to_string_lossy().to_string();
        let c = nombre.ends_with(".bin").then(|| fs::File::open(&f).map_err(|e| e.to_string()).and_then(|a| cabeza(&mut BufReader::new(a))));
        let Some(Ok(c)) = c else {
            let _ = fs::remove_file(&f); // (a medias, o de otra versión)
            continue;
        };
        for (k, v) in &c.dichos {
            e.tok.recuerda_dicho(*k, v);
        }
        if let Some(n) = nombre.strip_prefix("c-").and_then(|n| n.strip_suffix(".bin")) {
            dichos.push((n.to_string(), c.dichos));
        }
        let m = x.metadata().ok();
        unos.push(Uno { f, ids: c.ids, uso: m.as_ref().and_then(|m| m.modified().ok()).unwrap_or(SystemTime::UNIX_EPOCH), bytes: m.map(|m| m.len()).unwrap_or(0) });
    }
    // Las de otros modelos (o de versiones de antes), si hace un mes que nadie las usa.
    for x in fs::read_dir(raiz).into_iter().flatten().flatten().filter(|x| x.path() != dir && x.path().is_dir()) {
        let ultima = fs::read_dir(x.path()).into_iter().flatten().flatten().filter_map(|y| y.metadata().ok()?.modified().ok()).max();
        if ultima.and_then(|u| u.elapsed().ok()).map(|d| d > Duration::from_secs(30 * 86400)).unwrap_or(true) {
            let _ = fs::remove_dir_all(x.path());
        }
    }
    let mut l = Libro { dir, unos, charla: String::new(), fijas: 0, entera: false, dichos, ultimo: Instant::now() };
    l.limpia();
    *LIBRO.lock().unwrap_or_else(|e| e.into_inner()) = Some(l);
}

fn con_todo(e: &Engine, f: impl FnOnce(&mut Libro, &mut GpuState)) {
    let mut g = e.gpu.lock().unwrap_or_else(|p| p.into_inner());
    let mut l = LIBRO.lock().unwrap_or_else(|p| p.into_inner());
    if let (Some(l), Some(st)) = (l.as_mut(), g.as_mut()) {
        f(l, st);
    }
}

/// Antes de leer: lo que ya se leyó, si está en el disco y no en la tarjeta.
pub fn antes(e: &Engine, p: &Peticion) {
    con_todo(e, |l, st| {
        l.unos.retain(|u| u.f.exists()); // (Cece borra las de las charlas que borras)
        let sirve = |x: &Option<(crate::gmodel::GSession, Vec<u32>)>| x.as_ref().map(|(_, c)| c.len()).filter(|&n| n > 0 && n < p.ids.len() && p.ids.starts_with(&x.as_ref().unwrap().1));
        let (viva, foto, base) = (sirve(&st.live), sirve(&st.snap), sirve(&st.base));
        if viva.is_none() && foto.is_none() {
            l.guarda_charla(st); // (se deja por otra)
        }
        let hay = viva.or(foto).or(base).unwrap_or(0);
        if let Some(i) = l.mejor(p.ids).filter(|&i| l.unos[i].ids.len() > hay + GANA) {
            let n = l.unos[i].ids.len();
            match l.trae(st, i) {
                Ok(()) if n == p.base => {
                    let _ = st.mark_base(); // (para las demás charlas: ya está en la tarjeta)
                }
                Ok(()) => {}
                Err(e) => {
                    crate::ipc::log("info", format!("what was already read isn't used: {e}"));
                    (st.live, st.snap, st.base, st.trail) = (None, None, None, None);
                    l.quita(i);
                }
            }
        }
        l.charla = if nombre_vale(p.charla) { p.charla.to_string() } else { String::new() };
        l.fijas = p.base;
        l.ultimo = Instant::now();
    });
}

/// Recién leídas las instrucciones fijas (y nada más): al disco.
pub fn tras_base(st: &mut GpuState) {
    let mut l = LIBRO.lock().unwrap_or_else(|p| p.into_inner());
    let (Some(l), Some((_, c))) = (l.as_mut(), &st.live) else { return };
    if c.len() < VALE || l.unos.iter().any(|u| u.ids == *c) {
        return;
    }
    let k = c.iter().fold(3, |h, &t| super::mix(h, t as u64));
    if let Err(e) = l.guarda(st, &format!("i-{k:016x}.bin"), &[]) {
        crate::ipc::log("info", format!("the instructions weren't kept: {e}"));
    }
}

/// Después de contestar.
pub fn despues(e: &Engine, p: &Peticion, dichos: Vec<(u64, Vec<u32>)>) {
    con_todo(e, |l, st| {
        l.ultimo = Instant::now();
        if p.recado {
            // Como si no hubiera pasado: la charla sigue por donde iba.
            if let Some((s, c)) = st.snap.clone().filter(|(_, c)| c.len() < p.ids.len() && p.ids.starts_with(c)) {
                st.live = None;
                st.trail = None;
                if st.model.restore().is_ok() {
                    st.live = Some((s, c));
                }
            }
            return;
        }
        l.entera = !dichos.is_empty(); // (no lo es si se cortó, o si a este modelo no se le vuelve a mandar lo que razonó)
        if !l.charla.is_empty() {
            let charla = l.charla.clone();
            l.dichos_de(&charla).extend(dichos);
        }
    });
}

/// 🗑 Una charla borrada (o todas, con «*»): ni en el disco ni en la memoria.
pub fn olvida(charla: &str) {
    let mut l = LIBRO.lock().unwrap_or_else(|p| p.into_inner());
    let Some(l) = l.as_mut() else { return };
    let todas = charla == "*";
    let suyo = format!("c-{charla}.bin");
    for i in (0..l.unos.len()).rev() {
        let n = l.unos[i].f.file_name().and_then(|n| n.to_str()).unwrap_or("").to_string();
        if n == suyo || (todas && n.starts_with("c-")) {
            l.quita(i);
        }
    }
    l.dichos.retain(|d| !todas && d.0 != charla);
    if todas || l.charla == charla {
        l.charla.clear();
    }
}

/// 💤 Una charla parada un rato se guarda: al volver mañana, o si se cierra Cece, no hay que leerla otra vez.
pub fn vigila(e: std::sync::Weak<Engine>, turno: &'static Mutex<()>) {
    loop {
        std::thread::sleep(Duration::from_secs(3));
        let Some(e) = e.upgrade() else { return };
        let toca = LIBRO.lock().unwrap_or_else(|p| p.into_inner()).as_ref().is_some_and(|l| !l.charla.is_empty() && l.ultimo.elapsed() > Duration::from_secs(espera()));
        let Some(_mia) = toca.then(|| turno.try_lock().ok()).flatten() else { continue };
        con_todo(&e, |l, st| {
            l.guarda_charla(st);
            l.ultimo = Instant::now() + Duration::from_secs(3600); // (hasta que se vuelva a hablar)
        });
    }
}
fn espera() -> u64 {
    std::env::var("CECE_PRUEBA_PARADA").ok().and_then(|v| v.parse().ok()).unwrap_or(12)
}

pub fn suelta(e: &Arc<Engine>, turno: &'static Mutex<()>) {
    let e = Arc::downgrade(e);
    std::thread::spawn(move || vigila(e, turno)); // (con prioridad normal: mientras guarda, nadie más puede usar la tarjeta)
}

