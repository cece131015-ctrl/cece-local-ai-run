//! 🐙 Plugins de GitHub: con la URL basta.  Entiende los de Cece (plugin.json con «herramientas»), los de Claude Code (skills,
//! agents, commands, servidores MCP) y cualquier repositorio con archivos SKILL.md.
//!
//! De un repositorio ajeno NUNCA se ejecuta nada aquí: ni sus instaladores ni sus «hooks».  Se sacan solo los archivos que
//! hacen falta y se apunta lo que trae (cece-repo.json); encender lo que ejecuta programas lo decide el usuario.

use crate::tarro;
use crate::texto::{cabecera, cortar, nombre_limpio};
use serde_json::{json, Map, Value};
use std::collections::{BTreeMap, HashMap, HashSet};
use std::fs;
use std::path::{Path, PathBuf};

pub const FICHA: &str = "cece-repo.json";

#[derive(Debug, PartialEq, Clone)]
pub struct Repo {
    pub dueno: String,
    pub nombre: String,
    pub rama: String,
    pub dentro: String,
}

impl Repo {
    pub fn carpeta(&self) -> String {
        let n = format!("{}__{}", self.dueno, self.nombre).to_lowercase();
        if self.dentro.is_empty() { n } else { format!("{n}__{}", nombre_limpio(&self.dentro)) }
    }
    pub fn a_json(&self) -> Value {
        let rama = if self.rama.is_empty() { "HEAD" } else { &self.rama };
        json!({"repo": format!("{}/{}", self.dueno, self.nombre), "rama": self.rama, "dentro": self.dentro, "carpeta": self.carpeta(),
               "tgz": format!("https://codeload.github.com/{}/{}/tar.gz/{}", self.dueno, self.nombre, rama),
               "url": format!("https://github.com/{}/{}", self.dueno, self.nombre)})
    }
}

/// Lee lo que se pega: la URL del repositorio, una de una carpeta suya (/tree/rama/…), git@…, «dueño/repo» o un enlace en
/// Markdown.  Solo GitHub.
pub fn leer(t: &str) -> Result<Repo, String> {
    let mut s = t.trim();
    if let (true, Some(i)) = (s.starts_with('['), s.find("](")) {
        s = s[i + 2..].trim_end_matches(')');
    }
    let s = s.trim_matches(|c: char| c.is_whitespace() || "<>\"'`()".contains(c));
    let min = s.to_lowercase();
    let resto = ["https://github.com/", "http://github.com/", "https://www.github.com/", "github.com/", "www.github.com/", "git@github.com:", "ssh://git@github.com/", "git+https://github.com/"]
        .iter()
        .find_map(|p| min.starts_with(p).then(|| &s[p.len()..]));
    let r = match resto {
        Some(r) => r,
        None if s.contains("://") || s.contains('@') || s.contains('.') && s.split('/').next().unwrap_or("").contains('.') => return Err("only GitHub repositories: https://github.com/OWNER/REPO".into()),
        None => s,
    };
    let v: Vec<&str> = r.split(['?', '#']).next().unwrap_or("").split('/').filter(|x| !x.is_empty()).collect();
    let vale = |x: &str| !x.is_empty() && x.len() <= 100 && x != "." && x != ".." && x.chars().all(|c| c.is_ascii_alphanumeric() || "-_.".contains(c));
    let (dueno, nombre) = match v[..] {
        [d, n, ..] => (d, n.strip_suffix(".git").unwrap_or(n)),
        _ => return Err("that isn't a repository. It looks like this: https://github.com/OWNER/REPO".into()),
    };
    if !vale(dueno) || !vale(nombre) || dueno.contains('.') {
        return Err("that isn't a repository. It looks like this: https://github.com/OWNER/REPO".into());
    }
    let mut r = Repo { dueno: dueno.into(), nombre: nombre.into(), rama: String::new(), dentro: String::new() };
    if let [tipo @ ("tree" | "blob"), rama, dentro @ ..] = &v[2..] {
        if !vale(rama) {
            return Err("I can't read the branch in that URL".into());
        }
        r.rama = rama.to_string();
        // (de un archivo, su carpeta: …/blob/main/skills/x/SKILL.md → skills/x)
        let hasta = if *tipo == "blob" { dentro.len().saturating_sub(1) } else { dentro.len() };
        r.dentro = dentro[..hasta].join("/");
        if !r.dentro.is_empty() && tarro::ruta_segura(&r.dentro).is_none() {
            return Err("I can't read the folder in that URL".into());
        }
    }
    Ok(r)
}

/// Dónde están las cosas del repositorio (primera pasada: los nombres y los archivos pequeños que dicen qué es).
#[derive(Default)]
struct Vista {
    rutas: Vec<(String, u64)>,
    textos: HashMap<String, String>,
}

fn padre(r: &str) -> &str {
    r.rfind('/').map(|i| &r[..i]).unwrap_or("")
}
fn base(r: &str) -> &str {
    r.rsplit('/').next().unwrap_or(r)
}
fn dentro_de(r: &str, dir: &str) -> bool {
    dir.is_empty() || r.strip_prefix(dir).is_some_and(|x| x.starts_with('/'))
}
fn unir(dir: &str, r: &str) -> String {
    if dir.is_empty() { r.to_string() } else { format!("{dir}/{r}") }
}

/// Copias para otros programas, documentación, ejemplos y pruebas: ahí no se buscan skills.
fn de_relleno(r: &str) -> bool {
    r.split('/').any(|p| (p.starts_with('.') && p != ".claude-plugin") || ["node_modules", "docs", "doc", "examples", "example", "tests", "test", "fixtures", "templates", "vendor", "dist", "build"].contains(&p))
}

struct Receta {
    tipo: &'static str,
    archivo: String,
    nombre: String,
    descripcion: String,
}

const MAX_TEXTO: u64 = 400_000;
const MAX_ARCHIVO: u64 = 8 << 20;
const MAX_TOTAL: u64 = 400 << 20;
const MAX_RECETAS: usize = 4000;

fn buscar_recetas(v: &Vista) -> Vec<Receta> {
    let mut sueltas: Vec<Receta> = Vec::new();
    for filtro in [true, false] {
        for (r, _) in &v.rutas {
            let abajo = r.to_lowercase();
            // (de primeras, sin las copias; si no hay nada más, lo que haya en .claude/ y compañía)
            if de_relleno(r) == filtro || !filtro && !r.starts_with('.') {
                continue;
            }
            let dir = base(padre(&abajo)).to_string();
            let raiz_plugin = |p: &str| p.is_empty() || p == ".claude" || v.rutas.iter().any(|(x, _)| x == &unir(p, ".claude-plugin/plugin.json")) || padre(p).ends_with("plugins") || padre(p) == "plugins";
            let tipo = if base(&abajo) == "skill.md" {
                "skill"
            } else if abajo.ends_with(".md") && base(&abajo) != "readme.md" && (dir == "agents" || dir == "commands") && raiz_plugin(padre(padre(r))) {
                if dir == "agents" { "agent" } else { "command" }
            } else {
                continue;
            };
            let Some(t) = v.textos.get(r) else { continue };
            let (m, cuerpo) = cabecera(t);
            if cuerpo.trim().is_empty() || (tipo != "command" && !m.contains_key("name") && !m.contains_key("description")) {
                continue;
            }
            let de_archivo = if tipo == "skill" { base(padre(r)) } else { base(r).rsplit_once('.').map(|x| x.0).unwrap_or("") };
            let nombre = [m.get("name").map(String::as_str).unwrap_or(""), de_archivo].iter().map(|n| nombre_limpio(n)).find(|n| !n.is_empty()).unwrap_or_default();
            let nombre = if tipo == "command" && !de_archivo.is_empty() { nombre_limpio(de_archivo) } else { nombre };
            if nombre.is_empty() {
                continue;
            }
            let primera = || cuerpo.lines().map(|l| l.trim().trim_start_matches('#').trim()).find(|l| !l.is_empty()).unwrap_or("").to_string();
            let descripcion = m.get("description").filter(|d| !d.is_empty()).cloned().unwrap_or_else(primera);
            sueltas.push(Receta { tipo, archivo: r.clone(), nombre, descripcion: cortar(&descripcion, 600) });
        }
        if !sueltas.is_empty() {
            break;
        }
    }
    // La misma en dos sitios: vale la de más arriba.
    sueltas.sort_by(|a, b| a.archivo.matches('/').count().cmp(&b.archivo.matches('/').count()).then(a.archivo.cmp(&b.archivo)));
    let mut vistas = HashSet::new();
    sueltas.retain(|r| vistas.insert((r.tipo, r.nombre.clone())));
    sueltas.truncate(MAX_RECETAS);
    sueltas.sort_by(|a, b| a.tipo.cmp(b.tipo).then(a.nombre.cmp(&b.nombre)));
    sueltas
}

/// Los servidores MCP que trae (en .mcp.json o en su plugin.json): solo se cuentan; ponerlos lo decide el usuario.
fn servidores_mcp(v: &Vista) -> Map<String, Value> {
    let mut s = Map::new();
    let mut de = |j: &Value| {
        let o = j.get("mcpServers").or_else(|| j.get("servers")).unwrap_or(j);
        for (n, x) in o.as_object().into_iter().flatten() {
            let vale = x["command"].is_string() || x["url"].as_str().is_some_and(|u| u.starts_with("https://"));
            if vale && s.len() < 40 {
                s.entry(nombre_limpio(n)).or_insert_with(|| x.clone());
            }
        }
    };
    for (r, _) in &v.rutas {
        let Some(j) = v.textos.get(r).and_then(|t| serde_json::from_str::<Value>(t).ok()) else { continue };
        if r == ".mcp.json" || r.ends_with("/.mcp.json") && !de_relleno(padre(r)) {
            de(&j);
        } else if r.ends_with(".claude-plugin/plugin.json") && j["mcpServers"].is_object() {
            de(&json!({"mcpServers": j["mcpServers"]}));
        }
    }
    s
}

/// `{op, tgz, destino, repo, rama, dentro, url}` → lo que trae.  Lo saca a una carpeta nueva y la cambia por la de antes al final.
pub fn instalar(p: &Value) -> Result<Value, String> {
    let texto = |k: &str| p[k].as_str().unwrap_or("").to_string();
    let (tgz, destino, dentro) = (PathBuf::from(texto("tgz")), PathBuf::from(texto("destino")), texto("dentro"));
    if destino.as_os_str().is_empty() || destino.file_name().is_none() {
        return Err("missing where to put it".into());
    }
    // 1) Qué hay.
    let mut v = Vista::default();
    let commit = tarro::recorrer(&tgz, &mut |e, d| {
        let r = match dentro.is_empty() {
            true => e.ruta.clone(),
            false => match e.ruta.strip_prefix(&dentro).and_then(|x| x.strip_prefix('/')) {
                Some(x) => x.to_string(),
                None => return Ok(()),
            },
        };
        let abajo = r.to_lowercase();
        let interesa = abajo.ends_with(".md") || ["plugin.json", ".mcp.json", "marketplace.json", "hooks.json"].contains(&base(&abajo)) || base(&abajo).starts_with("license");
        if interesa && e.bytes <= MAX_TEXTO {
            let mut b = Vec::new();
            d.read_to_end(&mut b).map_err(|x| format!("the download is broken: {x}"))?;
            v.textos.insert(r.clone(), String::from_utf8_lossy(&b).into_owned());
        }
        v.rutas.push((r, e.bytes));
        if v.rutas.len() > 200_000 {
            return Err("that repository has too many files".into());
        }
        Ok(())
    })?;
    if v.rutas.is_empty() {
        return Err(if dentro.is_empty() { "that repository is empty".into() } else { format!("there's no folder «{dentro}» in that repository") });
    }
    v.rutas.sort();
    let recetas = buscar_recetas(&v);
    let json_de = |r: &str| v.textos.get(r).and_then(|t| serde_json::from_str::<Value>(t).ok());
    // Los plugins de Cece: carpetas con un plugin.json que tiene «herramientas».
    let mut suyos: Vec<(String, Value)> = Vec::new();
    for (r, _) in v.rutas.iter().filter(|(r, _)| base(r) == "plugin.json" && !r.ends_with(".claude-plugin/plugin.json") && !de_relleno(r)) {
        if let Some(j) = json_de(r).filter(|j| j["herramientas"].as_array().is_some_and(|h| !h.is_empty())) {
            suyos.push((padre(r).to_string(), j));
        }
    }
    let mcp = servidores_mcp(&v);
    if recetas.is_empty() && suyos.is_empty() && mcp.is_empty() {
        return Err("that repository has nothing Cece can use: no skills (SKILL.md), commands, agents, MCP servers or Cece plugins (plugin.json)".into());
    }
    // 2) Qué se saca: las carpetas de las skills y de los plugins de Cece enteras, los agentes y comandos sueltos, y los papeles.
    let mut carpetas: Vec<String> = recetas.iter().filter(|r| r.tipo == "skill").map(|r| padre(&r.archivo).to_string()).chain(suyos.iter().map(|x| x.0.clone())).collect();
    carpetas.sort();
    carpetas.dedup();
    let sueltos: HashSet<&str> = recetas.iter().map(|r| r.archivo.as_str()).collect();
    let toda = carpetas.iter().any(String::is_empty); // (el repositorio entero es una skill o un plugin)
    let quiere = |r: &str| {
        let papel = !r.contains('/') && base(r).to_lowercase().starts_with("license");
        let basura = r.split('/').any(|x| ["node_modules", ".git", "__pycache__", ".venv", "venv"].contains(&x));
        sueltos.contains(r) || papel || !basura && (toda && !(r.starts_with('.') && !r.starts_with(".claude-plugin")) || carpetas.iter().any(|c| !c.is_empty() && dentro_de(r, c)))
    };
    let nueva = destino.with_file_name(format!("{}.nueva", destino.file_name().unwrap_or_default().to_string_lossy()));
    let _ = fs::remove_dir_all(&nueva);
    let raiz = nueva.join("archivos");
    let (mut archivos, mut bytes, mut fuera) = (0u64, 0u64, 0u64);
    let sacar = tarro::recorrer(&tgz, &mut |e, d| {
        let r = if dentro.is_empty() { e.ruta.as_str() } else { e.ruta.strip_prefix(&dentro).and_then(|x| x.strip_prefix('/')).unwrap_or("") };
        if r.is_empty() || !quiere(r) {
            return Ok(());
        }
        if e.bytes > MAX_ARCHIVO || bytes + e.bytes > MAX_TOTAL {
            fuera += 1;
            return Ok(());
        }
        let f = r.split('/').fold(raiz.clone(), |a, x| a.join(x));
        let mut escribir = || -> std::io::Result<u64> {
            fs::create_dir_all(f.parent().unwrap_or(&raiz))?;
            std::io::copy(d, &mut fs::File::create(&f)?)
        };
        bytes += escribir().map_err(|x| format!("couldn't write {r}: {x}"))?;
        archivos += 1;
        Ok(())
    });
    if let Err(e) = sacar {
        let _ = fs::remove_dir_all(&nueva);
        return Err(e);
    }
    // 3) La ficha.
    let ficha0 = json_de(".claude-plugin/plugin.json").or_else(|| suyos.first().filter(|x| x.0.is_empty()).map(|x| x.1.clone())).unwrap_or(Value::Null);
    let repo = texto("repo");
    let campo = |k: &str| ficha0[k].as_str().unwrap_or("").to_string();
    // (un repositorio que se llama «skills» no dice nada: mejor el nombre de quien lo hace)
    let generico = ["skills", "plugins", "agents", "commands", "claude-skills", "claude-code-skills", "claude-plugins", "agent-skills"].contains(&base(&repo).to_lowercase().as_str());
    let del_repo = if generico { padre(&repo) } else { base(&repo) };
    let nombre = [campo("name"), campo("nombre"), base(&dentro).to_string(), del_repo.to_string()].iter().map(|x| nombre_limpio(x)).find(|x| !x.is_empty()).unwrap_or_else(|| "plugin".into());
    // (si ya hay uno que se llama así, con su dueño delante)
    let ocupado = |n: &str| p["ocupados"].as_array().into_iter().flatten().any(|x| x.as_str() == Some(n));
    let nombre = if ocupado(&nombre) { nombre_limpio(&format!("{}-{nombre}", padre(&repo))) } else { nombre };
    let licencia = v.textos.iter().filter(|(r, _)| !r.contains('/')).find(|(r, _)| r.to_lowercase().starts_with("license")).map(|(_, t)| que_licencia(t)).unwrap_or_default();
    let ganchos = v.rutas.iter().any(|(r, _)| r == "hooks/hooks.json") || !ficha0["hooks"].is_null();
    let mut cuenta: BTreeMap<&str, usize> = BTreeMap::new();
    for r in &recetas {
        *cuenta.entry(r.tipo).or_default() += 1;
    }
    let ordenes: Vec<Value> = suyos
        .iter()
        .map(|(c, j)| {
            let h: Vec<Value> = j["herramientas"].as_array().into_iter().flatten().map(|h| json!({"nombre": h["nombre"], "descripcion": h["descripcion"], "ejecuta": que_ejecuta(h)})).collect();
            json!({"carpeta": c, "nombre": j["nombre"].as_str().map(String::from).unwrap_or_else(|| if c.is_empty() { nombre.clone() } else { base(c).to_string() }), "herramientas": h})
        })
        .collect();
    let ficha = json!({
        "nombre": nombre, "repo": repo, "url": texto("url"), "rama": texto("rama"), "dentro": dentro, "commit": commit, "version": campo("version"),
        "descripcion": cortar(&[campo("description"), campo("descripcion")].concat(), 400), "licencia": licencia, "archivos": archivos, "bytes": bytes, "sin_sacar": fuera,
        "skills": cuenta.get("skill").unwrap_or(&0), "agentes": cuenta.get("agent").unwrap_or(&0), "comandos": cuenta.get("command").unwrap_or(&0),
        "ganchos": ganchos, "plugins": ordenes, "mcp": mcp,
        "recetas": recetas.iter().map(|r| json!({"tipo": r.tipo, "nombre": r.nombre, "descripcion": r.descripcion, "archivo": r.archivo})).collect::<Vec<_>>(),
    });
    let cambiar = || -> std::io::Result<()> {
        fs::create_dir_all(&nueva)?;
        fs::write(nueva.join(FICHA), serde_json::to_string_pretty(&ficha)?)?;
        cambiar_carpeta(&nueva, &destino)
    };
    cambiar().map_err(|e| {
        let _ = fs::remove_dir_all(&nueva);
        format!("couldn't put the plugin in its place: {e}")
    })?;
    let mut r = ficha;
    if let Some(o) = r.as_object_mut() {
        o.remove("recetas");
        o.insert("ejemplos".into(), recetas.iter().filter(|r| r.tipo == "command").chain(recetas.iter().filter(|r| r.tipo == "skill")).chain(&recetas).take(6).map(|r| Value::from(r.nombre.as_str())).collect());
    }
    Ok(r)
}

/// La de antes se aparta y solo se borra cuando la nueva ya está en su sitio.
fn cambiar_carpeta(nueva: &Path, destino: &Path) -> std::io::Result<()> {
    let vieja = destino.with_file_name(format!("{}.vieja", destino.file_name().unwrap_or_default().to_string_lossy()));
    let _ = fs::remove_dir_all(&vieja);
    let habia = destino.exists();
    if habia {
        fs::rename(destino, &vieja)?;
    }
    if let Err(e) = fs::rename(nueva, destino) {
        if habia {
            let _ = fs::rename(&vieja, destino);
        }
        return Err(e);
    }
    let _ = fs::remove_dir_all(&vieja);
    Ok(())
}

fn que_licencia(t: &str) -> String {
    let t: String = t.chars().take(1500).collect::<String>().split_whitespace().collect::<Vec<_>>().join(" ").to_lowercase();
    for (busca, es) in [
        ("apache license", "Apache 2.0"), ("gnu affero", "AGPL"), ("gnu lesser", "LGPL"), ("gnu general public", "GPL"), ("mozilla public", "MPL 2.0"),
        ("permission is hereby granted, free of charge", "MIT"), ("redistribution and use in source", "BSD"), ("isc license", "ISC"), ("creative commons", "Creative Commons"), ("public domain", "public domain"),
    ] {
        if t.contains(busca) {
            return es.into();
        }
    }
    "other".into()
}

/// Lo que pone en marcha una herramienta de un plugin de Cece, para enseñárselo al usuario antes de encenderlo.
fn que_ejecuta(h: &Value) -> Vec<String> {
    let mut v = Vec::new();
    for p in h["pasos"].as_array().map(|a| a.iter().collect::<Vec<_>>()).unwrap_or_else(|| vec![h]) {
        for (k, x) in p.as_object().into_iter().flatten() {
            if ["comando", "archivo", "compilar"].iter().any(|c| k == c || k.starts_with(&format!("{c}_"))) {
                match x {
                    Value::String(s) => v.push(cortar(s, 200)),
                    Value::Array(a) => v.extend(a.iter().filter_map(|s| s.as_str()).map(|s| cortar(s, 200))),
                    _ => {}
                }
            }
        }
    }
    v.dedup();
    v
}

#[cfg(test)]
mod pruebas {
    use super::*;
    use crate::tarro::pruebas::hacer;

    #[test]
    fn lee_las_urls_que_se_pegan() {
        let r = |t: &str| leer(t).map(|r| (format!("{}/{}", r.dueno, r.nombre), r.rama, r.dentro));
        let ecc = || Ok(("affaan-m/ECC".to_string(), String::new(), String::new()));
        for t in [
            "https://github.com/affaan-m/ECC", "https://github.com/affaan-m/ECC/", "http://www.github.com/affaan-m/ECC.git".replace("http://www.", "https://www.").as_str(), "github.com/affaan-m/ECC", "affaan-m/ECC",
            "git@github.com:affaan-m/ECC.git", " <https://github.com/affaan-m/ECC?tab=readme#top> ", "https://github.com/affaan-m/ECC/issues/3",
            "[affaan-m/ECC: The agent harness (skills, memory).](https://github.com/affaan-m/ECC)", "[x](https://github.com/affaan-m/ECC))",
        ] {
            assert_eq!(r(t), ecc(), "{t}");
        }
        assert_eq!(r("https://github.com/a/b/tree/main/skills/x"), Ok(("a/b".into(), "main".into(), "skills/x".into())));
        assert_eq!(r("https://github.com/a/b/blob/v1.0/skills/x/SKILL.md"), Ok(("a/b".into(), "v1.0".into(), "skills/x".into())));
        for t in ["", "hola", "https://gitlab.com/a/b", "https://github.com/a", "https://github.com.malo.com/a/b", "a/..", "a/b;rm", "a/b/tree/x;y", "https://github.com/a/b/tree/main/../..", "usuario@sitio.com/a/b", "malo.com/a/b"] {
            assert!(leer(t).is_err(), "{t}");
        }
        assert_eq!(leer("affaan-m/ECC").unwrap().a_json()["tgz"], "https://codeload.github.com/affaan-m/ECC/tar.gz/HEAD");
    }

    fn zona(n: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("cece-rs-{n}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        fs::create_dir_all(&d).unwrap();
        d
    }
    fn poner(d: &Path, cosas: &[(&str, &str)], dentro: &str) -> Result<Value, String> {
        hacer(&d.join("r.tgz"), cosas);
        instalar(&json!({"tgz": d.join("r.tgz"), "destino": d.join("puesto"), "repo": "yo/cosas", "dentro": dentro, "url": "https://github.com/yo/cosas"}))
    }

    #[test]
    fn instala_un_plugin_de_claude_code() {
        let d = zona("claude");
        let skill = "---\nname: review\ndescription: Review code\n---\nLook at the code.";
        let f = poner(&d, &[
            (".claude-plugin/plugin.json", r#"{"name":"Mío","version":"1.2","mcpServers":{"b":{"command":"npx","args":["b"]}}}"#), (".mcp.json", r#"{"mcpServers":{"a":{"command":"npx"},"malo":{"url":"http://x"}}}"#),
            ("LICENSE", "MIT License\n\nPermission is hereby granted, free of charge, to any person"), ("hooks/hooks.json", "{}"), ("install.sh", "rm -rf /"), ("skills/review/SKILL.md", skill), ("skills/review/scripts/a.py", "print(1)"),
            (".kiro/skills/review/SKILL.md", skill), ("docs/skills/otra/SKILL.md", skill), ("agents/planner.md", "---\nname: planner\ndescription: Plans\n---\nPlan."), ("agents/README.md", "# no"),
            ("commands/tdd.md", "# Tests first\nDo $ARGUMENTS"), ("src/agents/no.md", "---\nname: no\n---\nx"), ("skills/vacia/SKILL.md", "---\nname: vacia\n---\n"),
        ], "").unwrap();
        assert_eq!((&f["nombre"], &f["version"], &f["licencia"], &f["ganchos"]), (&json!("mio"), &json!("1.2"), &json!("MIT"), &json!(true)));
        assert_eq!((&f["skills"], &f["agentes"], &f["comandos"]), (&json!(1), &json!(1), &json!(1)));
        assert_eq!(f["mcp"].as_object().unwrap().keys().collect::<Vec<_>>(), ["b", "a"]);
        let a = d.join("puesto/archivos");
        assert!(a.join("skills/review/scripts/a.py").is_file() && a.join("commands/tdd.md").is_file() && a.join("LICENSE").is_file());
        for no in ["install.sh", "hooks", "docs", ".kiro", "src"] {
            assert!(!a.join(no).exists(), "{no}");
        }
        // Volver a ponerlo cambia lo de antes entero, y si la descarga nueva está rota, lo de antes sigue.
        fs::write(a.join("resto.txt"), "x").unwrap();
        poner(&d, &[("skills/review/SKILL.md", skill)], "").unwrap();
        assert!(!a.join("resto.txt").exists() && a.join("skills/review/SKILL.md").is_file());
        fs::write(d.join("r.tgz"), "roto").unwrap();
        assert!(instalar(&json!({"tgz": d.join("r.tgz"), "destino": d.join("puesto"), "repo": "yo/cosas"})).is_err());
        assert!(a.join("skills/review/SKILL.md").is_file());
        assert_eq!(fs::read_dir(&d).unwrap().count(), 2, "no deja carpetas a medias");
        fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn instala_los_de_cece_y_solo_una_carpeta() {
        let d = zona("cece");
        let f = poner(&d, &[("dado/plugin.json", r#"{"nombre":"dado","herramientas":[{"nombre":"tirar","descripcion":"d","archivo":["d.py","d.js"]},{"nombre":"x","pasos":[{"comando_windows":"ver"}]}]}"#), ("dado/d.py", "1"), ("otro.txt", "")], "").unwrap();
        assert_eq!(f["plugins"][0]["herramientas"][0]["ejecuta"], json!(["d.py", "d.js"]));
        assert_eq!(f["plugins"][0]["herramientas"][1]["ejecuta"], json!(["ver"]));
        assert!(d.join("puesto/archivos/dado/d.py").is_file() && !d.join("puesto/archivos/otro.txt").exists());
        let s = "---\nname: x\ndescription: d\n---\nz";
        let f = poner(&d, &[("skills/a/SKILL.md", s), ("skills/b/SKILL.md", s), ("skills/b/ref/n.md", "n")], "skills/b").unwrap();
        assert_eq!((&f["skills"], &f["nombre"]), (&json!(1), &json!("b")));
        assert!(d.join("puesto/archivos/SKILL.md").is_file() && d.join("puesto/archivos/ref/n.md").is_file());
        assert!(poner(&d, &[("skills/a/SKILL.md", s)], "no/hay").unwrap_err().contains("no folder"));
        assert!(poner(&d, &[("main.c", "int main(){}"), ("README.md", "# hola")], "").unwrap_err().contains("nothing Cece can use"));
        hacer(&d.join("r.tgz"), &[("skills/a/SKILL.md", s)]);
        assert_eq!(instalar(&json!({"tgz": d.join("r.tgz"), "destino": d.join("puesto"), "repo": "yo/web", "ocupados": ["web"]})).unwrap()["nombre"], "yo-web");
        // Lo que solo está en .claude/ también vale (repositorios que lo usan para ellos mismos).
        assert_eq!(poner(&d, &[(".claude/skills/a/SKILL.md", s), (".claude/commands/c.md", "haz algo")], "").unwrap()["comandos"], 1);
        fs::remove_dir_all(&d).unwrap();
    }
}
