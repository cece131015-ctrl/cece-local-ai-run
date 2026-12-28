//! 🦀 Cece en Rust.  Una sola puerta para el C++ (`cece_rs.h`): entra un JSON con la operación y sale otro con el resultado.
//! Un fallo aquí dentro nunca tira el programa: vuelve como error.

pub mod recetas;
pub mod repo;
pub mod tarro;
pub mod texto;
// Los turnos de la gráfica y la RAM, que usa el motor propio: van en esta misma biblioteca (dos de Rust no se enlazan juntas).
#[path = "../../nucleo/rust/turnos/src/turnos.rs"]
pub mod turnos;

use serde_json::{json, Value};
use std::ffi::{c_char, CStr, CString};

/// Atiende una petición.  Es lo mismo que llama el C++, pero con tipos de Rust (y lo que usan las pruebas).
pub fn atender(p: &Value) -> Result<Value, String> {
    match p["op"].as_str().unwrap_or("") {
        "version" => Ok(json!({"version": env!("CARGO_PKG_VERSION")})),
        "repo.leer" => repo::leer(p["url"].as_str().unwrap_or("")).map(|r| r.a_json()),
        "repo.instalar" => repo::instalar(p),
        "recetas.lista" => recetas::lista(p),
        "recetas.buscar" => recetas::buscar(p),
        "recetas.leer" => recetas::leer(p),
        otra => Err(format!("unknown operation «{otra}»")),
    }
}

fn atender_texto(t: &str) -> Value {
    let r = match serde_json::from_str::<Value>(t) {
        Ok(p) => std::panic::catch_unwind(|| atender(&p)).unwrap_or_else(|_| Err("internal error in the Rust part".into())),
        Err(e) => Err(format!("invalid JSON: {e}")),
    };
    match r {
        Ok(mut v) => {
            if let Some(o) = v.as_object_mut() {
                o.insert("ok".into(), true.into());
            }
            v
        }
        Err(e) => json!({"ok": false, "error": e}),
    }
}

/// # Safety
/// `peticion` tiene que ser una cadena de C (o nula).  Lo que devuelve se suelta con [`cece_rs_soltar`].
#[no_mangle]
pub unsafe extern "C" fn cece_rs(peticion: *const c_char) -> *mut c_char {
    let t = if peticion.is_null() { "".into() } else { unsafe { CStr::from_ptr(peticion) }.to_string_lossy() };
    // (un JSON no lleva ceros dentro: serde los escribe \u0000)
    CString::new(atender_texto(&t).to_string()).map(CString::into_raw).unwrap_or(std::ptr::null_mut())
}

/// # Safety
/// Solo con lo que devolvió [`cece_rs`], y una vez.
#[no_mangle]
pub unsafe extern "C" fn cece_rs_soltar(respuesta: *mut c_char) {
    if !respuesta.is_null() {
        drop(unsafe { CString::from_raw(respuesta) });
    }
}

#[cfg(test)]
mod pruebas {
    use super::*;

    #[test]
    fn la_puerta_de_c() {
        let ida = CString::new(r#"{"op":"version"}"#).unwrap();
        let v = unsafe { cece_rs(ida.as_ptr()) };
        let t = unsafe { CStr::from_ptr(v) }.to_str().unwrap().to_string();
        unsafe { cece_rs_soltar(v) };
        assert!(t.contains("\"ok\":true"), "{t}");
        for malo in ["", "{", "[]", r#"{"op":"nada"}"#] {
            assert_eq!(atender_texto(malo)["ok"], false, "{malo}");
        }
        let nulo = unsafe { cece_rs(std::ptr::null()) };
        assert!(!nulo.is_null());
        unsafe { cece_rs_soltar(nulo) };
    }
}
