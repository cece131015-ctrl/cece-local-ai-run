# 🦀 Cece in Rust, piece by piece

Cece is moving from C++ to Rust. Not all at once: each version moves a piece, that piece is tested on the five systems, and
Cece never stops working in the meantime.

## Already in Rust

| Piece | Where | Since |
|---|---|---|
| 🐙 Plugins and skills from GitHub: reading the repository, the safe `.tar.gz` reader, installing, searching skills | `rust/` | 6.7.0 |
| 🏁 The door to Cece Gigant Model Fast Motor: an HTTP server with the OpenAI format | `cmake/fast/cece.rs` | 6.7.0 |
| ⚡ What makes that engine faster: the sums with AVX-512, and copying ahead from the chat | `cmake/fast/cece_cpu.rs`, `cece_copia.rs` | 6.9.0 |
| 🥁 The graphics card and the CPU without waiting for each other | `cmake/fast/cece_ritmo.rs` | 6.9.2 |
| 📦 The experts that aren't in the card, in a RAM store of its own | `cmake/fast/cece_almacen.rs` | 6.9.3 |
| 📌 What the model has already read, kept on the disk | `cmake/fast/cece_leido.rs`, `cece_estado.rs` | 6.11.0 |
| 🎯 Which program suits each matrix best in this graphics card | `cmake/fast/cece_tarjeta.rs` | 6.9.4 |
| 📚 Reading many words at once in the graphics card | `cmake/fast/cece_lote.rs` | 6.11.0 |
| 🔁 GPU/RAM turns of the own engine | `nucleo/rust/turnos` | 5.x |

Cece Gigant Model Motor is a Rust program of its own, with two engines inside: Magnitude's and the one Cece Gigant Model Fast Motor is based on (credits: `nucleo/AVISOS.md`).

## How the two halves talk

`rust/` is a static library linked into the program. C++ calls one function with a JSON and gets another JSON back
(`rust/cece_rs.h`): no shared memory, no C++ types on the Rust side. A failure inside Rust comes back as an error message; it
can't close Cece. So each piece can move without touching the rest.

Without Rust on the computer, Cece still builds: only what exists in Rust alone is missing (plugins from GitHub and Cece Gigant
Model Motor).

## What's next, in order

1. `src/archivo_zip.hpp`: making and opening `.zip`, `.gz` and `.tar`.
2. Files: safe writing, chats, memory, settings.
3. Downloads and the catalog (Hugging Face).
4. Models by API: requests, retries, limits.
5. The server, the panel's API and the phone server.
6. The agent and its tools.
7. The commands and the terminal chat. Then the program itself is Rust and calls C++, instead of the other way round.
8. The own engine (`nucleo/`), last: it's where every millisecond counts, and its numbers must stay identical.

## What it won't change

- **It won't write more tokens per second by itself.** That depends on the engines: their inner loops are already SIMD, CUDA and
  Vulkan. What Rust gives is fewer memory bugs and crashes.
- **llama.cpp and ik_llama.cpp stay in C++.** They're other people's projects, updated every day. Cece keeps using them.

## Working on it

```bash
cargo test --manifest-path rust/Cargo.toml     # the tests of the Rust part
cmake -DCECE_RUST=OFF …                        # build without it
```
