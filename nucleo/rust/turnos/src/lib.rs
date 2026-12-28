//! 🔁 Los turnos de la gráfica y la RAM (turnos.rs), enlazados ellos solos con el núcleo en C++: sin dependencias ni biblioteca
//! estándar.  Dentro del programa entero van en la biblioteca de Cece en Rust (rust/), que incluye el mismo archivo.
#![cfg_attr(not(test), no_std)]

mod turnos;
pub use turnos::*;

#[cfg(not(test))]
#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! {
    loop {}
}

/// Sin `std` no hay desenrollado de pánicos (`panic = "abort"`), pero el `core` precompilado aún lo nombra: si el
/// programa de C++ toma de esta biblioteca alguna función auxiliar del compilador (divisiones de 128 bits…), el
/// enlazador pediría este símbolo.  Nunca se llama.
#[cfg(not(test))]
#[no_mangle]
pub extern "C" fn rust_eh_personality() {}
