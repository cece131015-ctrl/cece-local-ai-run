//! 📚 Las recetas: las skills, los agentes y los comandos que traen los plugins de GitHub.  Son instrucciones escritas para la IA;
//! aquí se listan, se busca la que viene bien y se leen.  Puede haber cientos: a la IA nunca se le mandan todas.

use crate::repo::FICHA;
use crate::texto::{cabecera, cortar, nombre_limpio, palabras};
use serde_json::{json, Value};
use std::collections::HashMap;
use std::fs;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};
use std::time::SystemTime;

pub struct Una {
    plugin: String,
    tipo: String,
    nombre: String,
    descripcion: String,
    archivo: PathBuf,
    raiz: PathBuf,
    pesos: HashMap<String, f32>,
    del_nombre: Vec<String>,
}

impl Una {
    fn entero(&self) -> String {
        format!("{}:{}", self.plugin, self.nombre)
    }
    fn a_json(&self) -> Value {
        json!({"nombre": self.nombre, "entero": self.entero(), "plugin": self.plugin, "tipo": self.tipo, "descripcion": self.descripcion})
    }
}

type Guardada = Option<(Vec<(PathBuf, Option<SystemTime>)>, Vec<String>, Arc<Vec<Una>>)>;
static CACHE: Mutex<Guardada> = Mutex::new(None);

/// Todas las de `carpeta` (una subcarpeta por repositorio), menos las de los plugins apagados.  Solo se vuelven a leer si cambian.
fn cargar(p: &Value) -> Arc<Vec<Una>> {
    let carpeta = PathBuf::from(p["carpeta"].as_str().unwrap_or(""));
    let apagados: Vec<String> = p["apagados"].as_array().into_iter().flatten().filter_map(|x| x.as_str().map(String::from)).collect();
    let mut fichas: Vec<(PathBuf, Option<SystemTime>)> = fs::read_dir(&carpeta)
        .into_iter()
        .flatten()
        .flatten()
        .map(|e| e.path())
        .filter(|d| !d.to_string_lossy().ends_with(".nueva") && !d.to_string_lossy().ends_with(".vieja"))
        .map(|d| d.join(FICHA))
        .filter_map(|f| fs::metadata(&f).ok().map(|m| (f, m.modified().ok())))
        .collect();
    fichas.sort();
    let mut c = CACHE.lock().unwrap_or_else(|e| e.into_inner());
    if let Some((f, a, v)) = c.as_ref() {
        if *f == fichas && *a == apagados {
            return Arc::clone(v);
        }
    }
    let mut v = Vec::new();
    for (f, _) in &fichas {
        let Some(j) = fs::read_to_string(f).ok().and_then(|t| serde_json::from_str::<Value>(&t).ok()) else { continue };
        let plugin = j["nombre"].as_str().unwrap_or("").to_string();
        if apagados.contains(&plugin) {
            continue;
        }
        let raiz = f.with_file_name("archivos");
        for r in j["recetas"].as_array().into_iter().flatten() {
            let t = |k: &str| r[k].as_str().unwrap_or("").to_string();
            let Some(archivo) = crate::tarro::ruta_segura(&t("archivo")) else { continue };
            let mut pesos: HashMap<String, f32> = HashMap::new();
            for (texto, peso) in [(t("nombre"), 3.0), (t("descripcion"), 1.0)] {
                for p in palabras(&texto) {
                    let x = pesos.entry(p).or_default();
                    *x = (*x + peso).min(4.0);
                }
            }
            v.push(Una { del_nombre: palabras(&t("nombre").replace(['-', '_'], " ")), plugin: plugin.clone(), tipo: t("tipo"), nombre: t("nombre"), descripcion: t("descripcion"), archivo: raiz.join(archivo), raiz: raiz.clone(), pesos });
        }
    }
    let v = Arc::new(v);
    *c = Some((fichas, apagados, Arc::clone(&v)));
    v
}

/// `{carpeta, apagados, empieza?}` → cuántas hay y, si se da un principio de nombre, las que empiezan (o contienen) eso.
pub fn lista(p: &Value) -> Result<Value, String> {
    let v = cargar(p);
    let max = p["max"].as_u64().unwrap_or(5000) as usize;
    let que = p["empieza"].as_str().unwrap_or("").to_lowercase();
    let mut r: Vec<(usize, &Una)> = v
        .iter()
        .filter_map(|u| {
            let donde = if que.is_empty() || u.nombre.starts_with(&que) || u.entero().starts_with(&que) { 0 } else if u.nombre.contains(&que) { 1 } else { return None };
            Some((donde, u))
        })
        .collect();
    r.sort_by_key(|(d, u)| (*d, u.tipo != "command", u.nombre.len()));
    let mut vistas = std::collections::HashSet::new();
    r.retain(|(_, u)| vistas.insert(u.entero())); // (la skill y el comando que se llaman igual: el comando, como al escribirlo)
    Ok(json!({"total": v.len(), "recetas": r.iter().take(max).map(|(_, u)| u.a_json()).collect::<Vec<_>>()}))
}

/// `{carpeta, apagados, texto, max, seguras?}` → las que más tienen que ver con el texto (BM25 con el nombre pesando más).
/// Con `seguras`, solo las que encajan de verdad: es lo que se le propone a la IA sin que nadie lo pida.
pub fn buscar(p: &Value) -> Result<Value, String> {
    let v = cargar(p);
    let max = p["max"].as_u64().unwrap_or(5) as usize;
    let seguras = p["seguras"].as_bool().unwrap_or(false);
    let mut q = palabras(&cortar(p["texto"].as_str().unwrap_or(""), 2000));
    q.sort();
    q.dedup();
    let n = v.len().max(1) as f32;
    let idf: Vec<(&String, f32)> = q.iter().map(|w| (w, v.iter().filter(|u| u.pesos.contains_key(w)).count() as f32)).filter(|x| x.1 > 0.0).map(|(w, d)| (w, (1.0 + (n - d + 0.5) / (d + 0.5)).ln())).collect();
    let medio = v.iter().map(|u| u.pesos.len()).sum::<usize>() as f32 / n;
    let mut r: Vec<(f32, usize, bool, &Una)> = v
        .iter()
        .filter_map(|u| {
            let (mut s, mut cuantas, mut en_nombre) = (0.0, 0, false);
            for (w, i) in &idf {
                if let Some(f) = u.pesos.get(*w) {
                    s += i * f * 2.2 / (f + 1.2 * (0.6 + 0.4 * u.pesos.len() as f32 / medio.max(1.0)));
                    cuantas += 1;
                    en_nombre |= *f >= 3.0;
                }
            }
            // (lo que el nombre dice y nadie ha pedido resta: «kotlin-review» si no se habla de Kotlin)
            let dichas = u.del_nombre.iter().filter(|w| q.contains(w)).count() as f32 / u.del_nombre.len().max(1) as f32;
            (cuantas > 0).then_some((s * (0.5 + 0.5 * dichas), cuantas, en_nombre, u))
        })
        .collect();
    r.sort_by(|a, b| b.0.total_cmp(&a.0).then_with(|| a.3.entero().cmp(&b.3.entero())));
    if seguras {
        let mejor = r.first().map(|x| x.0).unwrap_or(0.0);
        r.retain(|x| x.1 >= 2 && x.2 && x.0 >= mejor * 0.6);
    }
    Ok(json!({"total": v.len(), "recetas": r.iter().take(max).map(|x| x.3.a_json()).collect::<Vec<_>>()}))
}

fn encontrar<'a>(v: &'a [Una], nombre: &str) -> Result<&'a Una, String> {
    let que = nombre.trim().trim_start_matches('/').to_lowercase();
    let corto = nombre_limpio(que.rsplit(':').next().unwrap_or(&que));
    let iguales: Vec<&Una> = v.iter().filter(|u| u.nombre == corto && (!que.contains(':') || que.starts_with(&format!("{}:", u.plugin)))).collect();
    match iguales[..] {
        [] => Err(format!("there's no skill «{nombre}»")),
        // (con el mismo nombre en varios: el comando, que es lo que se escribe detrás de la barra; si no, el primero)
        _ => Ok(iguales.iter().find(|u| u.tipo == "command").unwrap_or(&iguales[0])),
    }
}

/// `{carpeta, apagados, nombre, archivo?, argumentos?, max?}` → sus instrucciones (o uno de los archivos de su carpeta).
pub fn leer(p: &Value) -> Result<Value, String> {
    let v = cargar(p);
    let u = encontrar(&v, p["nombre"].as_str().unwrap_or(""))?;
    let max = p["max"].as_u64().unwrap_or(60_000) as usize;
    let dir = u.archivo.parent().unwrap_or(&u.raiz);
    if let Some(a) = p["archivo"].as_str().map(|a| a.trim().trim_start_matches("./")).filter(|a| !a.is_empty()) {
        // (solo de los suyos: ni rutas de fuera ni enlaces que salgan)
        let f = crate::tarro::ruta_segura(a).map(|a| dir.join(a)).filter(|f| dentro(f, &u.raiz)).ok_or(format!("«{a}» isn't a file of that skill"))?;
        let t = fs::read(&f).map_err(|_| format!("«{a}» isn't a file of that skill"))?;
        return Ok(json!({"nombre": u.entero(), "texto": cortar(&String::from_utf8_lossy(&t), max)}));
    }
    let t = fs::read(&u.archivo).map(|b| String::from_utf8_lossy(&b).into_owned()).map_err(|e| format!("couldn't read «{}»: {e}", u.nombre))?;
    let cuerpo = cabecera(&t).1.trim();
    let args = p["argumentos"].as_str().unwrap_or("").trim();
    let usa = cuerpo.contains("$ARGUMENTS");
    let mut texto = cuerpo.replace("$ARGUMENTS", args).replace("${CLAUDE_PLUGIN_ROOT}", &u.raiz.to_string_lossy());
    texto = cortar(&texto, max);
    let otros = if u.tipo == "skill" { suyos(dir, dir, 0) } else { Vec::new() };
    Ok(json!({"nombre": u.entero(), "tipo": u.tipo, "texto": texto, "usa_argumentos": usa, "carpeta": dir.to_string_lossy(), "archivos": otros}))
}

fn dentro(f: &Path, raiz: &Path) -> bool {
    matches!((f.canonicalize(), raiz.canonicalize()), (Ok(f), Ok(r)) if f.starts_with(&r))
}

fn suyos(dir: &Path, base: &Path, hondo: usize) -> Vec<String> {
    let mut v = Vec::new();
    let mut e: Vec<PathBuf> = fs::read_dir(dir).into_iter().flatten().flatten().map(|x| x.path()).collect();
    e.sort();
    for f in e {
        if v.len() >= 40 {
            break;
        }
        if f.is_dir() {
            if hondo < 3 {
                v.extend(suyos(&f, base, hondo + 1));
            }
        } else if let Ok(r) = f.strip_prefix(base) {
            let r = r.to_string_lossy().replace('\\', "/");
            if r.to_lowercase() != "skill.md" {
                v.push(r);
            }
        }
    }
    v.truncate(40);
    v
}

#[cfg(test)]
mod pruebas {
    use super::*;
    use crate::tarro::pruebas::hacer;

    #[test]
    fn busca_y_lee() {
        let d = std::env::temp_dir().join(format!("cece-rs-recetas-{}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        fs::create_dir_all(d.join("todos")).unwrap();
        let s = |n: &str, x: &str| format!("---\nname: {n}\ndescription: {x}\n---\nInstructions of {n}. See references/a.md");
        let (a, b, c, e) = (s("security-review", "Find security bugs in code"), s("web-accessibility", "Audit pages for accessibility"), s("docker-patterns", "Docker images"), s("plan", "x"));
        hacer(&d.join("r.tgz"), &[
            ("skills/security-review/SKILL.md", &a), ("skills/security-review/references/a.md", "detalles"), ("skills/web-accessibility/SKILL.md", &b), ("skills/docker-patterns/SKILL.md", &c), ("agents/plan.md", &e),
            ("commands/plan.md", "Plan this: $ARGUMENTS"), ("LICENSE", "secreto"),
        ]);
        crate::repo::instalar(&json!({"tgz": d.join("r.tgz"), "destino": d.join("todos/yo__cosas"), "repo": "yo/cosas"})).unwrap();
        let p = |x: Value| {
            let mut b = json!({"carpeta": d.join("todos"), "apagados": []});
            b.as_object_mut().unwrap().extend(x.as_object().unwrap().clone());
            b
        };
        let nombres = |v: Value| v["recetas"].as_array().unwrap().iter().map(|x| x["nombre"].as_str().unwrap().to_string()).collect::<Vec<_>>();
        assert_eq!(nombres(buscar(&p(json!({"texto": "revisa la seguridad de mi código"}))).unwrap())[0], "security-review");
        assert_eq!(nombres(buscar(&p(json!({"texto": "¿Es accesible mi página? Mira la accesibilidad"}))).unwrap())[0], "web-accessibility");
        assert_eq!(nombres(buscar(&p(json!({"texto": "revisa la seguridad de mi código", "seguras": true}))).unwrap()), ["security-review"]);
        for t in ["hola, ¿qué tal?", "cuéntame un cuento de una página", ""] {
            assert!(nombres(buscar(&p(json!({"texto": t, "seguras": true}))).unwrap()).is_empty(), "{t}");
        }
        assert_eq!(nombres(lista(&p(json!({"empieza": "pla"}))).unwrap()), ["plan"]);
        let l = leer(&p(json!({"nombre": "/security-review"}))).unwrap();
        assert!(l["texto"].as_str().unwrap().starts_with("Instructions of security-review"));
        assert_eq!(l["archivos"], json!(["references/a.md"]));
        assert_eq!(leer(&p(json!({"nombre": "cosas:plan", "argumentos": "un juego"}))).unwrap()["texto"], "Plan this: un juego");
        assert_eq!(leer(&p(json!({"nombre": "security-review", "archivo": "references/a.md"}))).unwrap()["texto"], "detalles");
        for malo in ["../../LICENSE", "/etc/passwd", "no.md", ".."] {
            assert!(leer(&p(json!({"nombre": "security-review", "archivo": malo}))).is_err(), "{malo}");
        }
        assert!(leer(&p(json!({"nombre": "otro:plan"}))).is_err());
        // Apagado, no está (y la lista se vuelve a leer sola).
        assert_eq!(lista(&json!({"carpeta": d.join("todos"), "apagados": ["cosas"]})).unwrap()["total"], 0);
        assert_eq!(lista(&p(json!({}))).unwrap()["total"], 5);
        fs::remove_dir_all(&d).unwrap();
    }
}
