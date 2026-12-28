//! 📦 Los .tar.gz de GitHub, leídos por trozos (sin descomprimirlos enteros en la memoria) y sin fiarse de ellos: nada de rutas
//! hacia arriba, absolutas o con letras de disco, ni enlaces, ni nombres que Windows no admite.

use std::fs::File;
use std::io::{self, BufReader, Read};
use std::path::Path;

/// Lo que se está leyendo: su ruta dentro del repositorio (sin la carpeta de arriba, que pone GitHub) y cuánto ocupa.
pub struct Entrada {
    pub ruta: String,
    pub bytes: u64,
}

/// Una ruta de dentro del archivo que se puede crear en cualquier sistema; si no, nada.
pub fn ruta_segura(r: &str) -> Option<String> {
    if r.is_empty() || r.len() > 400 || r.starts_with(['/', '\\']) || r.contains(['\\', ':', '<', '>', '"', '|', '?', '*']) || r.chars().any(char::is_control) {
        return None;
    }
    for p in r.split('/') {
        let base = p.split('.').next().unwrap_or("").to_ascii_uppercase();
        let reservado = ["CON", "PRN", "AUX", "NUL"].contains(&base.as_str()) || base.len() == 4 && (base.starts_with("COM") || base.starts_with("LPT")) && base.as_bytes()[3].is_ascii_digit();
        if p.is_empty() || p == "." || p == ".." || p.ends_with(['.', ' ']) || reservado {
            return None;
        }
    }
    Some(r.to_string())
}

fn octal(b: &[u8]) -> u64 {
    if b.first().is_some_and(|x| x & 0x80 != 0) {
        return b.iter().skip(1).fold((b[0] & 0x7f) as u64, |a, x| a.wrapping_shl(8) | *x as u64); // (los de más de 8 GB)
    }
    b.iter().skip_while(|c| **c == b' ').take_while(|c| (b'0'..=b'7').contains(c)).fold(0, |a, c| a.wrapping_mul(8) + (c - b'0') as u64)
}

fn cadena(b: &[u8]) -> String {
    String::from_utf8_lossy(&b[..b.iter().position(|c| *c == 0).unwrap_or(b.len())]).into_owned()
}

/// Los datos «pax»: `LARGO clave=valor\n`, uno detrás de otro.
fn pax(b: &[u8]) -> Vec<(String, String)> {
    let (mut v, mut i) = (Vec::new(), 0);
    while let Some(e) = b[i..].iter().position(|c| *c == b' ') {
        let Some(n) = std::str::from_utf8(&b[i..i + e]).ok().and_then(|s| s.parse::<usize>().ok()).filter(|n| *n > e + 1 && i + n <= b.len()) else { break };
        let t = String::from_utf8_lossy(&b[i + e + 1..i + n - 1]).into_owned();
        if let Some((k, x)) = t.split_once('=') {
            v.push((k.to_string(), x.to_string()));
        }
        i += n;
    }
    v
}

/// Lo máximo que se acepta descomprimido (un .tar.gz diminuto puede ocupar terabytes).
const TOPE: u64 = 4 << 30;

/// Recorre un .tar.gz.  `cada` recibe cada archivo normal y de dónde leerlo (si no lo lee, se salta).  Devuelve el commit, que
/// GitHub apunta dentro.
pub fn recorrer(tgz: &Path, cada: &mut dyn FnMut(&Entrada, &mut dyn Read) -> Result<(), String>) -> Result<String, String> {
    let f = File::open(tgz).map_err(|e| format!("couldn't open the download: {e}"))?;
    let mut z = flate2::read::MultiGzDecoder::new(BufReader::with_capacity(1 << 16, f)).take(TOPE);
    let mal = |e: io::Error| format!("the download is broken or isn't a .tar.gz: {e}");
    let (mut commit, mut largo): (String, Option<String>) = (String::new(), None);
    let mut c = [0u8; 512];
    let mut primera = true;
    loop {
        if let Err(e) = z.read_exact(&mut c) {
            return if primera { Err(mal(e)) } else { Err("the download is cut short: try again".into()) };
        }
        if c.iter().all(|b| *b == 0) {
            return Ok(commit);
        }
        let suma: u64 = c.iter().enumerate().map(|(i, b)| if (148..156).contains(&i) { 32 } else { *b as u64 }).sum();
        if suma != octal(&c[148..156]) {
            return Err("the download is broken or isn't a .tar.gz".into());
        }
        primera = false;
        let (bytes, tipo) = (octal(&c[124..136]), c[156]);
        let relleno = bytes.next_multiple_of(512) - bytes;
        if matches!(tipo, b'x' | b'g' | b'L') {
            if bytes > 1 << 20 {
                return Err("the download has a header that is too big".into());
            }
            let mut b = vec![0; bytes as usize];
            z.read_exact(&mut b).map_err(mal)?;
            if tipo == b'L' {
                largo = Some(cadena(&b));
            }
            for (k, v) in if tipo == b'L' { Vec::new() } else { pax(&b) } {
                match (tipo, k.as_str()) {
                    (b'g', "comment") => commit = v,
                    (b'x', "path") => largo = Some(v),
                    _ => {}
                }
            }
            io::copy(&mut (&mut z).take(relleno), &mut io::sink()).map_err(mal)?;
            continue;
        }
        let nombre = largo.take().unwrap_or_else(|| {
            let (n, pre) = (cadena(&c[..100]), if &c[257..262] == b"ustar" { cadena(&c[345..500]) } else { String::new() });
            if pre.is_empty() { n } else { format!("{pre}/{n}") }
        });
        let mut datos = (&mut z).take(bytes);
        // (0 y nulo: un archivo normal.  Lo demás —carpetas, enlaces, dispositivos— no se saca)
        if let Some(r) = nombre.split_once('/').filter(|x| matches!(tipo, b'0' | 0) && !x.0.is_empty() && x.0 != "..").and_then(|x| ruta_segura(x.1)) {
            cada(&Entrada { ruta: r, bytes }, &mut datos)?;
        }
        io::copy(&mut datos, &mut io::sink()).map_err(mal)?;
        io::copy(&mut (&mut z).take(relleno), &mut io::sink()).map_err(mal)?;
    }
}

#[cfg(test)]
pub mod pruebas {
    use super::*;
    use std::io::Write;

    /// Un .tar.gz como los de GitHub (con su commit y su carpeta de arriba), con las entradas que se le den.
    pub fn hacer(donde: &Path, cosas: &[(&str, &str)]) {
        let mut t = Vec::new();
        let mut meter = |nombre: &str, tipo: u8, d: &[u8]| {
            let mut c = [0u8; 512];
            c[..nombre.len().min(100)].copy_from_slice(&nombre.as_bytes()[..nombre.len().min(100)]);
            c[100..107].copy_from_slice(b"0000644");
            c[124..135].copy_from_slice(format!("{:011o}", d.len()).as_bytes());
            c[156] = tipo;
            c[257..263].copy_from_slice(b"ustar\0");
            c[148..156].copy_from_slice(b"        ");
            let s: u64 = c.iter().map(|b| *b as u64).sum();
            c[148..155].copy_from_slice(format!("{s:06o}\0").as_bytes());
            t.extend_from_slice(&c);
            t.extend_from_slice(d);
            t.resize(t.len().next_multiple_of(512), 0);
        };
        meter("pax_global_header", b'g', b"52 comment=0123456789abcdef0123456789abcdef01234567\n");
        for (n, d) in cosas {
            let entera = if n.starts_with('/') || n.starts_with("..") { n.to_string() } else { format!("repo-main/{n}") };
            match d.strip_prefix("ENLACE:") {
                Some(_) => meter(&entera, b'2', b""),
                None if entera.len() > 100 => {
                    let v = format!(" path={entera}\n");
                    let mut l = v.len() + 2;
                    while l != format!("{l}{v}").len() {
                        l += 1;
                    }
                    meter("x", b'x', format!("{l}{v}").as_bytes());
                    meter("corto", b'0', d.as_bytes());
                }
                None => meter(&entera, b'0', d.as_bytes()),
            }
        }
        t.extend_from_slice(&[0; 1024]);
        let mut z = flate2::write::GzEncoder::new(File::create(donde).unwrap(), flate2::Compression::fast());
        z.write_all(&t).unwrap();
        z.finish().unwrap();
    }

    #[test]
    fn no_se_fia_de_las_rutas() {
        for r in ["", "/etc/x", "a/../b", "..", "C:/x", "a\\b", "a//b", "con", "a/NUL.txt", "lpt1", "a.", "a ", "a\nb", "a*b"] {
            assert_eq!(ruta_segura(r), None, "{r:?}");
        }
        for r in ["a", ".claude-plugin/plugin.json", "skills/ñ/SKILL.md", "console/a.md", "company.md"] {
            assert!(ruta_segura(r).is_some(), "{r}");
        }
    }

    #[test]
    fn recorre_un_tar_de_github() {
        let f = std::env::temp_dir().join(format!("cece-rs-tar-{}.tgz", std::process::id()));
        let largo = format!("skills/{}/SKILL.md", "x".repeat(120));
        hacer(&f, &[("README.md", "hola"), (&largo, "larga"), ("../fuera", "no"), ("/abs", "no"), ("enlace", "ENLACE:/etc/passwd"), ("vacio", "")]);
        let mut v = Vec::new();
        let commit = recorrer(&f, &mut |e, d| {
            let mut s = String::new();
            if e.ruta != "README.md" {
                d.read_to_string(&mut s).unwrap(); // (el README se salta sin leerlo)
            }
            v.push((e.ruta.clone(), s));
            Ok(())
        })
        .unwrap();
        assert_eq!(commit, "0123456789abcdef0123456789abcdef01234567");
        assert_eq!(v, [("README.md".into(), "".into()), (largo, "larga".into()), ("vacio".into(), "".into())] as [(String, String); 3]);
        let b = std::fs::read(&f).unwrap();
        std::fs::write(&f, &b[..b.len() / 2]).unwrap();
        assert!(recorrer(&f, &mut |_, _| Ok(())).is_err(), "cortado");
        std::fs::write(&f, b"<html>404</html>").unwrap();
        assert!(recorrer(&f, &mut |_, _| Ok(())).is_err(), "no es un tar.gz");
        std::fs::remove_file(&f).unwrap();
    }
}
