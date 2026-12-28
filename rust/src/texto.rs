//! Cosas de texto: la cabecera de los .md (el «frontmatter» de las skills), palabras para buscar y nombres seguros.

use std::collections::HashMap;

/// Separa la cabecera (`---` … `---`) de lo demás.  Entiende lo que usan las skills de verdad: `clave: valor`, valores entre
/// comillas y textos de varias líneas (`>` y `|`, o seguidos con sangría).
pub fn cabecera(t: &str) -> (HashMap<String, String>, &str) {
    let mut m = HashMap::new();
    let t = t.strip_prefix('\u{feff}').unwrap_or(t);
    let Some(resto) = t.strip_prefix("---").and_then(|r| r.strip_prefix("\r\n").or_else(|| r.strip_prefix('\n'))) else { return (m, t) };
    let mut fin = None;
    let mut donde = 0;
    for l in resto.split_inclusive('\n') {
        if l.trim_end() == "---" {
            fin = Some((donde, donde + l.len()));
            break;
        }
        donde += l.len();
    }
    let Some((a, b)) = fin else { return (m, t) };
    let mut clave = String::new();
    let mut lineas: Vec<&str> = Vec::new();
    let mut cerrar = |clave: &str, lineas: &mut Vec<&str>| {
        if !clave.is_empty() {
            let mut v: Vec<&str> = std::mem::take(lineas);
            if matches!(v.first(), Some(p) if p.trim().chars().all(|c| "|>+-".contains(c))) {
                v.remove(0);
            }
            let junto = v.iter().map(|x| x.trim()).filter(|x| !x.is_empty()).collect::<Vec<_>>().join(" ");
            m.insert(clave.to_lowercase(), sin_comillas(&junto));
        }
        lineas.clear();
    };
    for l in resto[..a].lines() {
        let empieza = !l.starts_with([' ', '\t', '#', '-']);
        match l.split_once(':').filter(|(k, _)| empieza && !k.trim().is_empty() && k.chars().all(|c| c.is_alphanumeric() || c == '-' || c == '_')) {
            Some((k, v)) => {
                cerrar(&clave, &mut lineas);
                clave = k.trim().to_string();
                lineas.push(v);
            }
            None => lineas.push(l),
        }
    }
    cerrar(&clave, &mut lineas);
    (m, resto[b..].trim_start_matches(['\r', '\n']))
}

fn sin_comillas(s: &str) -> String {
    let s = s.trim();
    for c in ['"', '\''] {
        if s.len() >= 2 && s.starts_with(c) && s.ends_with(c) {
            let d = &s[1..s.len() - 1];
            return if c == '"' { d.replace("\\\"", "\"").replace("\\n", " ") } else { d.replace("''", "'") };
        }
    }
    s.to_string()
}

/// Corta por letras (nunca por la mitad de una) y pone «…» si sobra.
pub fn cortar(s: &str, max: usize) -> String {
    match s.char_indices().nth(max) {
        Some((i, _)) => format!("{}…", s[..i].trim_end()),
        None => s.to_string(),
    }
}

/// Un nombre que vale en Windows, macOS y Linux, y para escribirlo detrás de una barra.
pub fn nombre_limpio(s: &str) -> String {
    let mut o = String::new();
    for c in s.trim().chars() {
        let c = sin_tilde(c.to_lowercase().next().unwrap_or(c));
        o.push(if c.is_ascii_alphanumeric() || c == '_' || c == '.' { c } else { '-' });
    }
    let mut r = String::new();
    for p in o.split('-').map(|p| p.trim_matches('.')).filter(|p| !p.is_empty()) {
        if !r.is_empty() {
            r.push('-');
        }
        r += p;
    }
    r.chars().take(64).collect()
}

fn sin_tilde(c: char) -> char {
    match c {
        'á' | 'à' | 'ä' | 'â' => 'a',
        'é' | 'è' | 'ë' | 'ê' => 'e',
        'í' | 'ì' | 'ï' | 'î' => 'i',
        'ó' | 'ò' | 'ö' | 'ô' => 'o',
        'ú' | 'ù' | 'ü' | 'û' => 'u',
        'ñ' => 'n',
        'ç' => 'c',
        _ => c,
    }
}

const VACIAS: &[&str] = &[
    "a", "an", "the", "and", "or", "of", "to", "in", "on", "for", "with", "is", "are", "be", "by", "as", "at", "it", "this", "that", "use", "used", "using", "when", "from", "into",
    "your", "you", "my", "me", "can", "will", "do", "does", "how", "what", "any", "all", "not", "make", "want", "need", "please", "some", "new", "via", "el", "la", "los", "las",
    "un", "una", "unos", "unas", "de", "del", "al", "y", "o", "u", "e", "en", "con", "por", "para", "que", "se", "es", "son", "lo", "le", "les", "su", "sus", "mi", "mis", "tu",
    "tus", "me", "te", "como", "si", "no", "haz", "hazme", "hacer", "quiero", "necesito", "puedes", "algo", "este", "esta", "esto", "ese", "esa", "mas", "muy", "ya", "todo", "toda",
    "crea", "creame", "dame", "pon", "sobre", "sin", "cuando", "porque", "hola", "gracias", "favor",
];

/// Del español al inglés, lo justo para encontrar una skill (casi todas están descritas en inglés).
const IDIOMAS: &[(&str, &str)] = &[
    ("prueba", "test"), ("probar", "test"), ("test", "test"), ("seguridad", "security"), ("seguro", "security"), ("vulnerabilidad", "vulnerability"), ("revisar", "review"),
    ("revisa", "review"), ("revision", "review"), ("codigo", "code"), ("programar", "code"), ("programa", "code"), ("pagina", "page"), ("web", "web"), ("sitio", "site"),
    ("diseno", "design"), ("disena", "design"), ("disenar", "design"), ("interfaz", "ui"), ("datos", "data"), ("dato", "data"), ("base", "database"), ("rendimiento", "performance"),
    ("rapido", "performance"), ("velocidad", "performance"), ("optimizar", "optimization"), ("optimiza", "optimization"), ("accesibilidad", "accessibility"), ("juego", "game"),
    ("videojuego", "game"), ("error", "error"), ("fallo", "bug"), ("arreglar", "fix"), ("arregla", "fix"), ("depurar", "debugging"), ("documentacion", "documentation"),
    ("documentar", "documentation"), ("documento", "document"), ("escribir", "writing"), ("escribe", "writing"), ("articulo", "article"), ("investigar", "research"),
    ("investiga", "research"), ("investigacion", "research"), ("mercado", "market"), ("arquitectura", "architecture"), ("servidor", "server"), ("nube", "cloud"),
    ("despliegue", "deployment"), ("desplegar", "deployment"), ("publicar", "deployment"), ("movil", "mobile"), ("aplicacion", "app"), ("imagen", "image"), ("video", "video"),
    ("voz", "voice"), ("traducir", "translation"), ("traduccion", "translation"), ("correo", "email"), ("presentacion", "slides"), ("diapositiva", "slides"), ("planificar", "plan"),
    ("planifica", "plan"), ("plan", "plan"), ("resumen", "summary"), ("resumir", "summary"), ("limpiar", "clean"), ("limpia", "clean"), ("refactorizar", "refactor"),
    ("contenedor", "docker"), ("aprender", "learning"), ("agente", "agent"), ("memoria", "memory"), ("busqueda", "search"), ("buscar", "search"), ("busca", "search"),
    ("patron", "patterns"), ("ventas", "sales"), ("cliente", "customer"), ("dinero", "finance"), ("precio", "pricing"), ("contrato", "contract"), ("animacion", "animation"),
    ("formulario", "form"), ("cuenta", "auth"), ("contrasena", "auth"), ("usuario", "user"), ("red", "network"), ("archivo", "file"), ("subir", "upload"),
];

/// Las palabras de un texto para buscar: sin tildes, sin las vacías, en singular y, las que se sabe, también en inglés.
pub fn palabras(t: &str) -> Vec<String> {
    let mut v = Vec::new();
    let mut p = String::new();
    for c in t.chars().chain(std::iter::once(' ')) {
        let c = sin_tilde(c.to_lowercase().next().unwrap_or(c));
        if c.is_alphanumeric() || (c == '+' || c == '#') && !p.is_empty() {
            p.push(c);
            continue;
        }
        if p.chars().count() >= 2 && p.chars().any(char::is_alphabetic) && !VACIAS.contains(&p.as_str()) {
            let r = raiz(&p);
            if let Some((_, en)) = IDIOMAS.iter().find(|(es, _)| *es == r || *es == p) {
                let en = raiz(en);
                if en != r {
                    v.push(en);
                }
            }
            v.push(r);
        }
        p.clear();
    }
    v
}

fn raiz(p: &str) -> String {
    if p.is_ascii() && p.len() > 4 {
        for (fin, pone) in [("ies", "y"), ("sses", "ss"), ("ing", ""), ("es", "e"), ("s", "")] {
            if let Some(r) = p.strip_suffix(fin).filter(|r| r.len() >= 3 && !(fin == "s" && r.ends_with('s'))) {
                let r = if fin == "es" && ["or", "on", "al", "ad", "ch", "sh"].iter().any(|x| r.ends_with(x)) { r.to_string() } else { format!("{r}{pone}") };
                return if fin == "ing" && r.len() > 3 && r.as_bytes()[r.len() - 1] == r.as_bytes()[r.len() - 2] { r[..r.len() - 1].to_string() } else { r };
            }
        }
    }
    p.to_string()
}

#[cfg(test)]
mod pruebas {
    use super::*;

    #[test]
    fn lee_cabeceras_de_verdad() {
        let (m, c) = cabecera("---\nname: review\ndescription: \"Checks: code\"\nmetadata:\n  origin: X\n---\n\n# Hola\n");
        assert_eq!((m["name"].as_str(), m["description"].as_str(), c), ("review", "Checks: code", "# Hola\n"));
        let (m, c) = cabecera("---\r\nname: a\r\ndescription: >-\r\n  una\r\n  dos\r\ntools: [\"Read\"]\r\n---\r\nx");
        assert_eq!((m["description"].as_str(), m["tools"].as_str(), c), ("una dos", "[\"Read\"]", "x"));
        for t in ["sin cabecera", "---\nname: a\nsin cerrar", ""] {
            assert_eq!(cabecera(t).1, t);
        }
    }

    #[test]
    fn nombres_y_palabras() {
        assert_eq!(nombre_limpio(" Señal / Código!! v2 "), "senal-codigo-v2");
        assert_eq!(nombre_limpio("../../etc"), "etc");
        assert_eq!(cortar("áéíóú", 3), "áéí…");
        assert!(palabras("revisa la seguridad de mi página").starts_with(&["review".into(), "revisa".into(), "security".into()]));
        assert_eq!(palabras("Testing the queries"), ["test", "query"]);
    }
}
