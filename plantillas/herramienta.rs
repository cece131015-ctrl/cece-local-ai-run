// {{NOMBRE}} · {{HERRAMIENTA}} (Rust: se compila solo la primera vez con rustc) - plugin de cece-local-ai-run
// Entrada (stdin): JSON con los argumentos; en una cadena de pasos, la salida del paso anterior.  Salida: stdout.
use std::io::Read;

fn main() {
    let mut e = String::new();
    std::io::stdin().read_to_string(&mut e).ok();
    let texto = e.split("\"texto\"").nth(1).and_then(|r| r.split('"').nth(1)).unwrap_or(e.trim());
    println!("Rust recibió: {}", texto);
}
