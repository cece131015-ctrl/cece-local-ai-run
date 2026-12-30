//! 🏁 La puerta de Cece al motor de Fast Motor (de quién es: nucleo/AVISOS.md): su motor de inferencia, sin su aplicación.
//!
//! Este archivo es de Cece: cmake/fast.cmake lo añade a su código al compilar «cece-fast».  Abre UN modelo (el .gguf
//! que se le diga, no solo los de su catálogo) y habla como la API de OpenAI en 127.0.0.1, igual que los otros motores de Cece.
//! No usa nada más de lo suyo: ni sus herramientas, ni el control del ordenador, ni sus instrucciones, ni sus retoques del texto.

use crate::json::{self, Json};
use crate::runtime::{self, leido, GenParams};
use crate::tokenizer::{ChatMessage, Effort, ToolCall};
use crate::{gguf, hw, os, pool};
use std::io::{BufRead, BufReader, Read, Write};
use std::net::{TcpListener, TcpStream};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, OnceLock};

type Escucha = Box<dyn FnMut(&Json) + Send>;
/// Quien recibe lo que el motor va diciendo (los tokens).  Su aplicación lo leía por la salida estándar; aquí va a la petición.
static ESCUCHA: Mutex<Option<Escucha>> = Mutex::new(None);

pub fn recoger(msg: &Json) {
    if let Some(f) = ESCUCHA.lock().unwrap_or_else(|e| e.into_inner()).as_mut() {
        f(msg);
    }
}

/// Las arquitecturas comprobadas contra llama.cpp (los mismos números) y que aquí van con herramientas.
const SABE: &[&str] = &["qwen4exp", "qwen35moe", "qwen3moe", "lfm2moe"];

static MOTOR: OnceLock<Arc<runtime::Engine>> = OnceLock::new();
static TURNO: Mutex<()> = Mutex::new(());
static CONTEXTO: OnceLock<usize> = OnceLock::new();

pub fn principal() -> i32 {
    van();
    let a: Vec<String> = std::env::args().skip(1).collect();
    let de = |k: &str| a.iter().position(|x| x == k).and_then(|i| a.get(i + 1)).cloned();
    let hay = |k: &str| a.iter().any(|x| x == k);
    if hay("--version") {
        println!("cece-fast {}", env!("CARGO_PKG_VERSION"));
        return 0;
    }
    if hay("--list-devices") {
        println!("{}", hw::probe().to_json());
        return 0;
    }
    #[cfg(feature = "banco")]
    if let Some(f) = de("--bench") {
        return crate::cece_banco::principal(&f).map_err(|e| eprintln!("error: {e}")).is_err() as i32;
    }
    match servir(&de, &hay) {
        Ok(()) => 0,
        Err(e) => {
            eprintln!("error: {e}");
            1
        }
    }
}

static COPIA: AtomicBool = AtomicBool::new(false);
static COPIADAS: Mutex<(usize, usize)> = Mutex::new((0, 0)); // (propuestas y acertadas en la última respuesta)

pub fn copia() -> bool {
    COPIA.load(Ordering::Relaxed)
}
pub fn copiadas(propuestas: usize, aciertos: usize) {
    *COPIADAS.lock().unwrap_or_else(|e| e.into_inner()) = (propuestas, aciertos);
}

static INICIO: OnceLock<std::time::Instant> = OnceLock::new();
/// Segundos desde que se abrió (para el registro).
pub fn van() -> f64 {
    INICIO.get_or_init(std::time::Instant::now).elapsed().as_secs_f64()
}

/// 🔥 Recién abierto, la tarjeta está casi vacía de expertos y se llena poco a poco, mientras contesta: leer así iba cuatro veces más despacio.  Se
/// llena de golpe antes de empezar (uno o dos segundos), si se sabe cuáles se usan más.
fn caliente(motor: &runtime::Engine, parar: &AtomicBool) {
    let mut g = motor.gpu.lock().unwrap_or_else(|e| e.into_inner());
    let Some(st) = g.as_mut() else { return };
    let (hay, caben) = st.model.cached_experts();
    if hay * 10 >= caben * 9 || st.model.usage().2.iter().all(|x| *x <= 0.0) {
        return;
    }
    let (t0, mut n) = (std::time::Instant::now(), 0);
    while !parar.load(Ordering::Relaxed) && t0.elapsed().as_secs_f64() < 8.0 {
        match st.model.warm_step(160) {
            Ok(k) if k > 0 => n += k,
            _ => break,
        }
    }
    if n == 0 {
        return;
    }
    eprintln!("[cece] {:.1}s {n} experts put on the card before reading, in {:.1}s", van(), t0.elapsed().as_secs_f64());
}

/// Cada respuesta tal como la escribió (con lo que razonó): al volver a mandar la charla, se reconoce y no hay que leerla otra vez.
static DICHOS: Mutex<Vec<(u64, Vec<u32>)>> = Mutex::new(Vec::new());
pub fn dicho(k: u64, ids: &[u32]) {
    let mut d = DICHOS.lock().unwrap_or_else(|e| e.into_inner());
    if d.len() < 64 {
        d.push((k, ids.to_vec()));
    }
}

/// (en qué se fue el tiempo de leer, para el registro: sin nada del texto)
pub fn leyo(n: usize, ya: usize, ms: f64, como: String) {
    if n > 64 {
        eprintln!("[cece] {:.1}s read {n} words at {:.0} per second ({ya} were already read): {como}", van(), n as f64 * 1000.0 / ms.max(0.001));
    }
}

fn servir(de: &dyn Fn(&str) -> Option<String>, hay: &dyn Fn(&str) -> bool) -> Result<(), String> {
    let modelo = de("--model").ok_or("usage: cece-fast --model FILE.gguf --port N [--context N] [--draft FOLDER] [--usage FILE] [--keep FOLDER] [--exact] [--no-copy] [--any-card] [--check] [--cpu]")?;
    let puerto: u16 = de("--port").and_then(|p| p.parse().ok()).ok_or("--port is missing")?;
    let contexto = de("--context").and_then(|c| c.parse::<usize>().ok()).unwrap_or(32768).clamp(2048, 1 << 20);
    let g = gguf::Model::open(std::path::Path::new(&modelo))?;
    let arq = g.meta().str("general.architecture").unwrap_or("").to_string();
    if !SABE.contains(&arq.as_str()) {
        return Err(format!("unsupported architecture «{arq}»"));
    }
    if g.shards.iter().flat_map(|s| &s.tensors).any(|t| t.name == "per_layer_token_embd.scale") {
        return Err("this file's n-gram table carries a scale that this engine ignores: its answers would be wrong".into());
    }
    // Así se le dice a su cargador (que solo conoce sus carpetas) qué abrir.
    for (op, var) in [("--model", "LMX_FILE"), ("--draft", "LMX_DRAFT"), ("--usage", "LMX_USAGE"), ("--device", "LMX_DEVICE"), ("--threads", "LMX_THREADS")] {
        if let Some(v) = de(op) {
            std::env::set_var(var, v);
        }
    }
    if hay("--any-card") {
        std::env::set_var("LMX_ANY_DEVICE", "1"); // (también una integrada: la de un portátil que tiene la dedicada apagada)
    }
    if hay("--exact") {
        // De fábrica elige algunos expertos por estar ya en la gráfica, aunque no fueran los mejores (los 5 primeros de 8 sí).
        std::env::set_var("LMX_CBIAS", "0");
    }
    let cpu = hay("--cpu");
    if cpu {
        std::env::set_var("LMX_CPU", "1");
    }
    // Sin su borrador (y con la gráfica), escribe varias de golpe copiando de lo que ya está en la conversación: cece_copia.rs.
    COPIA.store(!cpu && !hay("--no-copy") && de("--draft").is_none(), Ordering::Relaxed);
    let oye = TcpListener::bind(("127.0.0.1", puerto)).map_err(|e| format!("couldn't listen on 127.0.0.1:{puerto}: {e}"))?;
    std::thread::spawn(move || {
        for s in oye.incoming().flatten() {
            std::thread::spawn(move || {
                let _ = atender(s);
            });
        }
    });
    os::disable_power_throttling();
    let hilos = crate::compute_threads();
    pool::init(hilos);
    let (motor, _) = runtime::load("cece", hilos, contexto, None, de("--draft").is_some())?;
    if let (Some(por), false) = (&motor.slow, cpu) {
        return Err(format!("can't use the graphics card: {por}")); // (con la CPU, los otros motores de Cece van mejor)
    }
    if hay("--check") {
        let mut g = motor.gpu.lock().unwrap_or_else(|e| e.into_inner());
        let st = g.as_mut().ok_or("--check needs the graphics card")?;
        println!("AVX-512 on the CPU: {}", if cfg!(target_arch = "x86_64") && crate::cece_cpu::hay() { "yes" } else { "no" });
        let (expertos, a) = st.model.comparar()?;
        expertos.iter().for_each(|l| println!("{l}"));
        let (pasadas, b) = st.model.comparar_pasadas()?;
        pasadas.iter().for_each(|l| println!("{l}"));
        let bien = a && b;
        println!("{}", if bien { "All the same." } else { "NOT the same." });
        std::process::exit(if bien { 0 } else { 1 });
    }
    eprintln!("[cece] turbo {}", motor.turbo);
    let motor = Arc::new(motor);
    if !cpu {
        // Llena la gráfica con los expertos más usados mientras ya se puede hablar con él.
        if !cfg!(target_os = "macos") {
            runtime::start_ram_warm(&motor);
        }
        runtime::WARMING.store(true, Ordering::Relaxed);
        let debil = Arc::downgrade(&motor);
        std::thread::spawn(move || runtime::warm(debil));
    }
    let _ = CONTEXTO.set(contexto);
    if let (Some(raiz), false) = (de("--keep"), cpu) {
        // (cada modelo, con cada ajuste que cambia lo que se guarda, en su carpeta)
        use std::hash::{Hash, Hasher};
        let m = std::path::Path::new(&modelo);
        let mut h = std::collections::hash_map::DefaultHasher::new();
        let datos = std::fs::metadata(m).map(|x| (x.len(), x.modified().ok().and_then(|t| t.duration_since(std::time::UNIX_EPOCH).ok()).map(|d| d.as_secs()))).ok();
        (m.file_name(), datos, de("--draft").is_some(), hay("--exact"), include_bytes!("gmodel.rs"), include_bytes!("turbo.rs")).hash(&mut h); // (y lo que decide cómo es ese estado)
        leido::abre(&motor, std::path::Path::new(&raiz), &format!("{:016x}", h.finish()));
        leido::suelta(&motor, &TURNO);
    }
    let _ = MOTOR.set(motor);
    eprintln!("[cece] ready on 127.0.0.1:{puerto} (in {:.1}s)", van());
    loop {
        std::thread::park();
    }
}

struct Pedido {
    metodo: String,
    ruta: String,
    cuerpo: Vec<u8>,
}

fn leer(s: &TcpStream) -> std::io::Result<Pedido> {
    let mut r = BufReader::new(s.take(64 << 20));
    let mut l = String::new();
    r.read_line(&mut l)?;
    let mut p = l.split_whitespace();
    let (metodo, ruta) = (p.next().unwrap_or("").to_string(), p.next().unwrap_or("").split('?').next().unwrap_or("").to_string());
    let (mut largo, mut espera) = (0usize, false);
    loop {
        l.clear();
        if r.read_line(&mut l)? == 0 || l.trim().is_empty() {
            break;
        }
        if let Some((k, v)) = l.split_once(':') {
            match k.trim().to_ascii_lowercase().as_str() {
                "content-length" => largo = v.trim().parse().unwrap_or(0),
                "expect" => espera = true,
                _ => {}
            }
        }
    }
    if espera {
        let mut e: &TcpStream = s;
        e.write_all(b"HTTP/1.1 100 Continue\r\n\r\n")?;
    }
    let mut cuerpo = vec![0; largo.min(64 << 20)];
    r.read_exact(&mut cuerpo)?;
    Ok(Pedido { metodo, ruta, cuerpo })
}

fn contestar(mut s: &TcpStream, codigo: &str, j: &Json) -> std::io::Result<()> {
    let b = j.to_string();
    s.write_all(format!("HTTP/1.1 {codigo}\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{b}", b.len()).as_bytes())
}

fn fallo(m: &str) -> Json {
    Json::obj().set("error", Json::obj().set("message", m).set("type", "invalid_request_error"))
}

fn atender(s: TcpStream) -> std::io::Result<()> {
    s.set_nodelay(true)?;
    let p = leer(&s)?;
    match (p.metodo.as_str(), p.ruta.as_str()) {
        ("GET", "/health") => match MOTOR.get() {
            Some(m) => contestar(&s, "200 OK", &Json::obj().set("status", "ok").set("turbo", m.turbo)),
            None => contestar(&s, "503 Service Unavailable", &Json::obj().set("status", "loading model")),
        },
        ("GET", "/v1/models") => contestar(&s, "200 OK", &Json::obj().set("object", "list").set("data", vec![Json::obj().set("id", "local").set("object", "model")])),
        // 🗑 Una charla borrada en Cece: aquí tampoco queda nada.
        ("POST", "/forget") => {
            if let Some(c) = std::str::from_utf8(&p.cuerpo).ok().and_then(|t| json::parse(t).ok()).and_then(|j| j.str_of("chat").map(str::to_string)) {
                leido::olvida(&c);
            }
            contestar(&s, "200 OK", &Json::obj().set("ok", true))
        }
        ("POST", "/v1/chat/completions") => match (MOTOR.get(), std::str::from_utf8(&p.cuerpo).ok().and_then(|t| json::parse(t).ok())) {
            (None, _) => contestar(&s, "503 Service Unavailable", &fallo("the model is still loading")),
            (_, None) => contestar(&s, "400 Bad Request", &fallo("the body isn't JSON")),
            (Some(m), Some(j)) => charlar(m, &j, s),
        },
        _ => contestar(&s, "404 Not Found", &fallo("not found")),
    }
}

fn texto_de(c: Option<&Json>) -> String {
    match c {
        Some(Json::Str(s)) => s.clone(),
        Some(Json::Arr(v)) => v.iter().filter_map(|p| p.str_of("text")).collect::<Vec<_>>().join("\n"),
        _ => String::new(),
    }
}

/// Un JSON escrito como lo hace Python (con un espacio detrás de «:» y «,»): así vieron las herramientas estos modelos al entrenarlos.
fn a_la_python(j: &Json, o: &mut String) {
    match j {
        Json::Arr(v) => {
            o.push('[');
            for (i, x) in v.iter().enumerate() {
                if i > 0 {
                    o.push_str(", ");
                }
                a_la_python(x, o);
            }
            o.push(']');
        }
        Json::Obj(m) => {
            o.push('{');
            for (i, (k, x)) in m.iter().enumerate() {
                if i > 0 {
                    o.push_str(", ");
                }
                o.push_str(&Json::Str(k.clone()).to_string());
                o.push_str(": ");
                a_la_python(x, o);
            }
            o.push('}');
        }
        x => o.push_str(&x.to_string()),
    }
}

fn mensajes(j: &Json) -> Vec<ChatMessage> {
    let mut v = Vec::new();
    for m in j.get("messages").and_then(|m| m.as_arr()).unwrap_or(&[]) {
        let rol = match m.str_of("role").unwrap_or("user") {
            "developer" => "system",
            r @ ("system" | "user" | "assistant" | "tool") => r,
            _ => "user",
        };
        let mut c = ChatMessage::new(rol, texto_de(m.get("content")));
        c.reasoning = m.str_of("reasoning_content").unwrap_or("").to_string();
        for t in m.get("tool_calls").and_then(|t| t.as_arr()).unwrap_or(&[]) {
            let Some(f) = t.get("function") else { continue };
            let mut args = Vec::new();
            let a = f.str_of("arguments").and_then(|a| json::parse(a).ok()).or_else(|| f.get("arguments").cloned());
            if let Some(Json::Obj(o)) = a {
                for (k, x) in o.iter() {
                    args.push((k.clone(), match x {
                        Json::Str(s) => s.clone(),
                        x => x.to_string(),
                    }));
                }
            }
            c.tool_calls.push(ToolCall { name: f.str_of("name").unwrap_or("").to_string(), args });
        }
        v.push(c);
    }
    v
}

/// Una respuesta de antes con sus llamadas escritas en el texto, como las guarda Cece («<tool_call>{…}</tool_call>»): si es una de las que escribió el
/// modelo a su manera, como la escribió.  Si no se reconoce, se queda como está.
fn a_su_manera(tok: &crate::tokenizer::Tokenizer, m: ChatMessage) -> ChatMessage {
    if m.role != "assistant" || !m.tool_calls.is_empty() || !m.content.contains("<tool_call>") || tok.recall(&m).is_some() {
        return m;
    }
    let (mut texto, mut resto, mut llamadas) = (String::new(), m.content.as_str(), Vec::new());
    while let Some(i) = resto.find("<tool_call>") {
        texto.push_str(&resto[..i]);
        let d = &resto[i + 11..];
        let f = d.find("</tool_call>").unwrap_or(d.len());
        let Some(j) = json::parse(d[..f].trim()).ok() else { return m };
        let Some(nombre) = j.str_of("name") else { return m };
        let args = match j.get("arguments") {
            Some(Json::Obj(o)) => o.iter().map(|(k, x)| (k.clone(), match x {
                Json::Str(s) => s.clone(),
                x => x.to_string(),
            })).collect(),
            _ => Vec::new(),
        };
        llamadas.push(ToolCall { name: nombre.to_string(), args });
        resto = d.get(f + 12..).unwrap_or("");
    }
    texto.push_str(resto);
    let mut otra = ChatMessage::new("assistant", texto.trim().to_string());
    otra.reasoning = m.reasoning.clone();
    otra.tool_calls = llamadas;
    if tok.recall(&otra).is_some() { otra } else { m }
}

/// Cuántas palabras del principio son las instrucciones fijas (las que Cece dice que lo son, o las del sistema enteras).
fn fijas(tok: &crate::tokenizer::Tokenizer, ms: &[ChatMessage], esfuerzo: Effort, lista: Option<&str>, letras: Option<usize>, ids: &[u32]) -> usize {
    let Some(s) = ms.first().filter(|m| m.role == "system") else { return 0 };
    let mut n = letras.unwrap_or(s.content.len()).min(s.content.len());
    while !s.content.is_char_boundary(n) {
        n -= 1;
    }
    let corto = [ChatMessage::new("system", s.content[..n].to_string())];
    let Ok(v) = crate::tokenizer::chat_prompt_full(tok, &corto, esfuerzo, lista, false) else { return 0 };
    let igual = v.iter().zip(ids).take_while(|(a, b)| a == b).count().min(ids.len().saturating_sub(1));
    if igual < 64 { 0 } else { igual }
}

/// Lo que pide la herramienta para ese dato: el modelo lo escribe todo como texto, y un número tiene que volver como número.
fn con_su_tipo(herramientas: &[Json], nombre: &str, clave: &str, v: &str) -> Json {
    let tipo = herramientas
        .iter()
        .filter_map(|h| h.get("function"))
        .find(|f| f.str_of("name") == Some(nombre))
        .and_then(|f| f.get("parameters")?.get("properties")?.get(clave)?.str_of("type").map(str::to_string));
    if tipo.as_deref() == Some("string") {
        return Json::from(v);
    }
    match json::parse(v.trim()) {
        Ok(x) if tipo.is_some() || !matches!(x, Json::Str(_)) => x,
        _ => Json::from(v),
    }
}

fn charlar(motor: &Arc<runtime::Engine>, j: &Json, s: TcpStream) -> std::io::Result<()> {
    let ms = mensajes(j);
    if ms.is_empty() {
        return contestar(&s, "400 Bad Request", &fallo("«messages» is empty"));
    }
    let _mia = TURNO.lock().unwrap_or_else(|e| e.into_inner()); // (de una en una)
    let herramientas: Vec<Json> = j.get("tools").and_then(|t| t.as_arr()).map(|t| t.to_vec()).unwrap_or_default();
    let lista = (!herramientas.is_empty()).then(|| {
        let mut o = String::from("\n");
        for h in &herramientas {
            a_la_python(h, &mut o);
            o.push('\n');
        }
        o
    });
    let esfuerzo = match j.str_of("reasoning_effort").unwrap_or("none") {
        "none" | "off" => Effort::Off,
        "minimal" | "low" => Effort::Low,
        "xhigh" | "max" => Effort::XHigh,
        _ => Effort::High,
    };
    let ms: Vec<ChatMessage> = ms.into_iter().map(|m| a_su_manera(&motor.tok, m)).collect();
    let mut ids = match crate::tokenizer::chat_prompt_with(&motor.tok, &ms, esfuerzo, lista.as_deref()) {
        Ok(v) => v,
        Err(e) => return contestar(&s, "400 Bad Request", &fallo(&e)),
    };
    // «cece_no_think»: que conteste sin pensar, pero con las instrucciones de siempre.  El nivel va escrito al principio de todo: si cambiara
    // para un recado (el título, las notas), habría que leer la charla entera, y otra vez al volver.
    let sin_pensar = j.bool_of("cece_no_think").unwrap_or(false);
    if sin_pensar {
        crate::tokenizer::close_think(&motor.tok, &mut ids);
    }
    let base = fijas(&motor.tok, &ms, esfuerzo, lista.as_deref(), j.num_of("cece_base").map(|n| n.max(0.0) as usize), &ids);
    let esfuerzo = if sin_pensar { Effort::Off } else { esfuerzo };
    let mut g = GenParams::for_effort(esfuerzo, j.num_of("max_tokens").or_else(|| j.num_of("max_completion_tokens")).map(|n| n.max(1.0) as usize).unwrap_or(usize::MAX));
    g.temp = j.num_of("temperature").map(|x| x as f32).unwrap_or(g.temp);
    g.top_p = j.num_of("top_p").map(|x| x as f32).filter(|x| *x > 0.0).unwrap_or(g.top_p);
    g.top_k = j.num_of("top_k").map(|x| x as usize).filter(|x| *x > 0).unwrap_or(g.top_k);
    g.tools = lista.is_some();
    g.summary = true; // (solo quita una cosa: que vuelva a empezar la respuesta si no le gusta cómo empieza)
    let corriente = j.bool_of("stream").unwrap_or(false);
    let parar = Arc::new(AtomicBool::new(false));
    let salida = Arc::new(Mutex::new((s.try_clone()?, false, String::new(), String::new()))); // (abierta, texto, razonamiento)
    if corriente {
        let (o, p) = (Arc::clone(&salida), Arc::clone(&parar));
        *ESCUCHA.lock().unwrap_or_else(|e| e.into_inner()) = Some(Box::new(move |m| {
            let mut o = o.lock().unwrap_or_else(|e| e.into_inner());
            let trozo = match m.str_of("type") {
                Some("tokens") => {
                    let t = m.str_of("text").unwrap_or("");
                    if t.is_empty() || m.bool_of("redo").unwrap_or(false) {
                        return;
                    }
                    let k = if m.bool_of("think").unwrap_or(false) { "reasoning_content" } else { "content" };
                    format!("data: {}\n\n", Json::obj().set("choices", vec![Json::obj().set("index", 0usize).set("delta", Json::obj().set(k, t))]))
                }
                // (mientras lee: señales de vida, y así se nota si ya no hay nadie)
                Some("gen_start" | "gen_progress" | "tool_prep") => ": reading\n\n".to_string(),
                _ => return,
            };
            let o = &mut *o;
            if abrir(&mut o.0, &mut o.1).is_err() || o.0.write_all(trozo.as_bytes()).is_err() {
                p.store(true, Ordering::Relaxed);
            }
        }));
    }
    if j.bool_of("cache_prompt") == Some(false) {
        motor.olvidar(); // (para medir: que lea el prompt entero)
    }
    copiadas(0, 0);
    DICHOS.lock().unwrap_or_else(|e| e.into_inner()).clear();
    let que = leido::Peticion { ids: &ids, base, charla: j.str_of("cece_chat").unwrap_or(""), recado: j.bool_of("cece_errand").unwrap_or(false) };
    let medir = j.bool_of("cache_prompt") == Some(false); // (ni lo del disco)
    if !medir {
        leido::antes(motor, &que);
    }
    caliente(motor, &parar);
    let r = runtime::run_turn(motor, "cece", &ids, &g, &parar, if medir { 0 } else { base });
    if !medir {
        leido::despues(motor, &que, std::mem::take(&mut *DICHOS.lock().unwrap_or_else(|e| e.into_inner())));
    }
    *ESCUCHA.lock().unwrap_or_else(|e| e.into_inner()) = None;
    motor.save_usage(); // (qué expertos se usan más: con eso llena la gráfica la próxima vez.  A este programa lo cierran de golpe)
    let mut o = salida.lock().unwrap_or_else(|e| e.into_inner());
    let t = match r {
        Ok(t) => t,
        Err(e) if o.1 => {
            let _ = o.0.write_all(format!("data: {}\n\ndata: [DONE]\n\n", fallo(&e)).as_bytes());
            return Ok(());
        }
        Err(e) => return contestar(&o.0, "400 Bad Request", &fallo(&e)),
    };
    // (en qué se fue el tiempo, para el registro: sin nada del texto)
    if let (true, Some(st)) = (t.n > 16, motor.gpu.lock().unwrap_or_else(|e| e.into_inner()).as_mut()) {
        eprintln!("[cece] {:.1}s {} words at {:.1} per second, {}: {}", van(), t.n, (t.n - 1) as f64 / t.secs.max(1e-6), st.model.forma(), st.model.take_stats(t.n));
    }
    let llamadas: Vec<Json> = t
        .calls
        .iter()
        .enumerate()
        .map(|(i, c)| {
            let mut args = Json::obj();
            for (k, v) in &c.args {
                args.push(k, con_su_tipo(&herramientas, &c.name, k, v));
            }
            Json::obj().set("index", i).set("id", format!("call_{}", i + 1)).set("type", "function").set("function", Json::obj().set("name", c.name.as_str()).set("arguments", args.to_string()))
        })
        .collect();
    let fin = if !llamadas.is_empty() { "tool_calls" } else if t.full || t.n >= g.max_tokens { "length" } else { "stop" };
    let leidos = t.prompt.saturating_sub(t.reused);
    let uso = Json::obj()
        .set("prompt_tokens", t.prompt)
        .set("completion_tokens", t.n)
        .set("total_tokens", t.prompt + t.n)
        .set("prompt_tokens_details", Json::obj().set("cached_tokens", t.reused));
    let (propuestas, aciertos) = *COPIADAS.lock().unwrap_or_else(|e| e.into_inner());
    let mut tiempos = Json::obj()
        .set("prompt_per_second", leidos as f64 * 1000.0 / t.ttft_ms.max(0.001))
        .set("predicted_per_second", if t.n > 1 { (t.n - 1) as f64 / t.secs.max(1e-6) } else { 0.0 });
    if propuestas > 0 {
        tiempos = tiempos.set("draft_n", propuestas).set("draft_n_accepted", aciertos);
    }
    if !corriente {
        let mut m = Json::obj().set("role", "assistant").set("content", t.text.as_str());
        if !t.reasoning.is_empty() {
            m.push("reasoning_content", t.reasoning.as_str());
        }
        if !llamadas.is_empty() {
            m.push("tool_calls", llamadas);
        }
        return contestar(&o.0, "200 OK", &Json::obj().set("choices", vec![Json::obj().set("index", 0usize).set("message", m).set("finish_reason", fin)]).set("usage", uso).set("timings", tiempos));
    }
    let (s, abierta) = { let o = &mut *o; (&mut o.0, &mut o.1) };
    abrir(s, abierta)?;
    if !llamadas.is_empty() {
        s.write_all(format!("data: {}\n\n", Json::obj().set("choices", vec![Json::obj().set("index", 0usize).set("delta", Json::obj().set("tool_calls", llamadas))])).as_bytes())?;
    }
    let ultimo = Json::obj().set("choices", vec![Json::obj().set("index", 0usize).set("delta", Json::obj()).set("finish_reason", fin)]).set("usage", uso).set("timings", tiempos);
    s.write_all(format!("data: {ultimo}\n\ndata: [DONE]\n\n").as_bytes())
}

fn abrir(s: &mut TcpStream, abierta: &mut bool) -> std::io::Result<()> {
    if !*abierta {
        *abierta = true;
        s.write_all(b"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n")?;
    }
    Ok(())
}

#[cfg(test)]
mod pruebas {
    use super::*;

    #[test]
    fn herramientas_ida_y_vuelta() {
        let j = json::parse(r#"{"tools":[{"type":"function","function":{"name":"leer","parameters":{"type":"object","properties":{"n":{"type":"integer"},"ruta":{"type":"string"},"si":{"type":"boolean"},"v":{"type":"array"}}}}}],
            "messages":[{"role":"developer","content":[{"type":"text","text":"Sé breve"}]},{"role":"assistant","content":null,"reasoning_content":"mm","tool_calls":[{"function":{"name":"leer","arguments":"{\"n\": 3, \"ruta\": \"a b\"}"}}]},{"role":"tool","content":"ñ"}]}"#).unwrap();
        let m = mensajes(&j);
        assert_eq!((m[0].role.as_str(), m[0].content.as_str()), ("system", "Sé breve"));
        assert_eq!((m[1].content.as_str(), m[1].reasoning.as_str(), m[1].tool_calls[0].name.as_str()), ("", "mm", "leer"));
        assert_eq!(m[1].tool_calls[0].args, vec![("n".to_string(), "3".to_string()), ("ruta".to_string(), "a b".to_string())]);
        assert_eq!((m[2].role.as_str(), m[2].content.as_str()), ("tool", "ñ"));
        let h = j.get("tools").and_then(|t| t.as_arr()).unwrap().to_vec();
        for (k, v, sale) in [("n", " 12\n", "12"), ("ruta", "12", "\"12\""), ("ruta", "{\"a\":1}", "\"{\\\"a\\\":1}\""), ("si", "true", "true"), ("v", "[1, 2]", "[1,2]"), ("otro", "7", "7"), ("otro", "hola", "\"hola\"")] {
            assert_eq!(con_su_tipo(&h, "leer", k, v).to_string(), sale, "{k}={v}");
        }
        let mut o = String::new();
        a_la_python(&json::parse(r#"{"a":[1,"x"],"b":{}}"#).unwrap(), &mut o);
        assert_eq!(o, r#"{"a": [1, "x"], "b": {}}"#);
    }
}
