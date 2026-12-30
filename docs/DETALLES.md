# 📖 Details

Install in depth, hardware, catalog, folders and tests. Back to the [README](../README.md).

## ⚡ One-line install

| System | Command |
|---|---|
| 🪟 Windows (x64 or ARM64), PowerShell | `irm https://raw.githubusercontent.com/cece131015-ctrl/cece-local-ai-run/main/instalar-web.ps1 \| iex` |
| 🐧 Linux · 🍎 macOS · 🤖 Termux (x64 or ARM64) | `curl -fsSL https://raw.githubusercontent.com/cece131015-ctrl/cece-local-ai-run/main/instalar-web.sh \| bash` |

It downloads the code, installs only what's missing (Git, Visual Studio Build Tools with C++, CMake, the Vulkan SDK; on
Linux the compiler and Vulkan packages with apt, dnf, pacman, zypper, apk or Termux's `pkg`), builds everything and
leaves it in `%LOCALAPPDATA%\cece-local-ai\bin` (or `~/.local/share/cece-local-ai`), with the short alias `cece`.
**Running the same line again updates everything** (also `cece update program`). It also downloads the Android app
(`cece.apk`) and connects the coding tools it finds (`cece integrate --auto`; `CECE_SIN_INTEGRAR=1` skips that).

- Before running it you can set `$env:CECE_BACKENDS = "vulkan"` (or `cuda,vulkan`) and `$env:CECE_NATIVO = "1"`.
- `$env:CECE_SIN_ACTUALIZAR = "1"`: don't update the tools.
- **Smart App Control:** if Windows has it on, it blocks every program built on the PC (`MSB8066 … 4551`); the
  installer detects it and explains how to turn it off (it never changes it for you).
- If the build fails, the log goes to `%LOCALAPPDATA%\cece-local-ai\compilacion.log`; it retries once and, if it's the
  Vulkan part, finishes without it (CPU only). An antivirus blocking freshly built programs is the usual cause.

## 💪 ARM64

| System | What happens |
|---|---|
| Windows on ARM | builds with the Visual Studio ARM64 tools (`-A ARM64`), CPU tuned for the machine; Vulkan if the SDK is there; no CUDA. ik_llama.cpp doesn't build there yet (its code is x86/GCC-only on Windows): the own engine reads the prompt |
| Linux ARM64 | built natively for the CPU it runs on (`GGML_NATIVE`) |
| Android (Termux) | built natively with clang (`pkg install …`), 2 build jobs; the phone becomes a Cece server (below) |

### 🤖 Termux: the phone as a server

The installer points the library at the phone's storage (`~/storage/shared`, after Android asks for permission), can
turn on SSH (port 8022) and writes `~/.termux/boot/cece-servidor` so `cece serve` starts by itself with the Termux:Boot
app. From another device: open the phone's address (port 8090) and type the code.

## 📱 The Android app

`android/` is a small WebView app built **without Gradle** (`android/compilar.sh`: aapt2, javac, d8, zipalign,
apksigner). The CI builds it on every change and publishes it as the
[android-latest](https://github.com/cece131015-ctrl/cece-local-ai-run/releases/tag/android-latest) release. It looks
for the PC on the Wi-Fi (or opens a pairing link from the QR, or asks for the address) and, if the PC changes its address,
finds it again: the PC proves that it knows the key before the app sends it. It handles uploads and downloads, the microphone
and full-screen video. The phone page links to it when it isn't opened inside the app.

## Any hardware

One program works with any CPU and GPU: every GPU backend and every CPU variant is a separate library, loaded at start
if your machine can use it.

| GPU | Backend | Alternative |
| --- | --- | --- |
| NVIDIA GeForce RTX 50, 40, 30, 20 (and GTX 16) | CUDA (RTX 50 needs CUDA 12.8+) | Vulkan · nvdriver (Linux) |
| AMD Radeon RX 9000 to 5000, AI PRO R9700 | Vulkan, or ROCm if built | ROCm/HIP |
| AMD integrated: Radeon 8060S/8050S (Strix Halo), 890M, 780M… | Vulkan, with unified memory | ROCm/HIP |
| Intel Arc B and A, Arc 140V, Iris Xe | Vulkan, or SYCL if built | SYCL (oneAPI) |
| Apple M1 to M4 | Metal | — |
| No GPU | CPU: picks the variant (SSE4.2, AVX2, AVX-512, Zen 4, ARM…) | — |

- **One card seen by two backends** (an RTX by CUDA and by Vulkan) is used once, with the better one.
- **Several GPUs, even of different brands,** share the model.
- **Any amount of RAM.** The engine measures its speed and the RAM→GPU link (the first time, saved in `equipo.json`).
  If the model doesn't fit, it's read from the SSD.
- `cece computer` shows what it sees and uses. By hand: `--backend vulkan` (or `cuda`, `nvdriver`, `rocm`, `sycl`,
  `metal`, `cpu`), `--gpu 0,1` or `--cpu`; or once for all: `cece settings backend …`.

## Install by hand

| System | Command |
| --- | --- |
| **Windows** | `instalar.bat` (or `.\instalar.ps1`) · `-Backends cuda,vulkan` · `-Nativo` |
| **Linux / macOS / Termux** | `./instalar.sh` · `./instalar.sh cuda,vulkan` · `./instalar.sh nvdriver` (asks first) · `--nativo` |

`hip` (ROCm) and `sycl` (oneAPI) are **experimental**.

## 🧮 Tokens-per-second calculator

On the web: https://cece131015-ctrl.github.io/cece-local-ai-run/ (offline: `herramientas/calculadora-tokens.html`).
Pick board, CPU, GPU, RAM, SSD and model; it estimates read and write tok/s. An estimate, not a measurement.

## 🎯 Hardware profiles

```
cece profile            # list the profiles
cece profile 16-32      # table by quantization
cece chat --equipo 16-32
```

## 📁 Models and user folders

Inside the data folder (`%LOCALAPPDATA%\cece-local-ai` on Windows):

- **`Modelos`**: **every model**. What you download with `install` goes there, and any `.gguf` you drop in shows up in
  `models` and can be used by name. `CECE_MODELOS=other/folder` picks another one.
- **`UserAndChats`**: chats, long-term memory (`/remember`), each chat's saved context, settings, cloud keys
  (`claves.json`) and local API keys (`claves-api.json`, hashed). `CECE_USUARIO=other/folder` picks another one.

```
Modelos/<id>/<quant>/…                         the GGUF files
UserAndChats/chats/YYYYMMDD-HHMMSS-title.json  one file per chat
UserAndChats/projects/                         what the AI creates, unless you choose another folder
UserAndChats/contexto/*.kv                     what the model already read in each chat
UserAndChats/memoria.json                      long-term memory
UserAndChats/config.json                       settings
catalogo.json                                  the catalog, with what it discovers
plugins/                                       the AI plugins
plugins-github/                                the ones installed from GitHub
```

For private models on Hugging Face: `HF_TOKEN=…`.

## Catalog

`install` picks **the biggest quantization that fits in VRAM + RAM**; if none fits, the smallest one (read from the SSD).
`--cuant` picks by hand. A name that isn't in the catalog is searched on Hugging Face (trusted quantizers first), added
to `catalogo.json`, and its GGUF is read (architecture, experts, context, chat template) to show how it would be split.
`cece update --todos` asks Hugging Face for every DeepSeek, Qwen and Kimi GGUF from trusted quantizers.

## Files

```
src/cece-local-ai-run.cpp   commands, install and chat
src/motor.hpp               llama.cpp backend, sampling per model family, Ctrl+C
src/motor_cece.hpp          the own engine (mixed: ik_llama.cpp reads, own engine writes)
src/lector.hpp · lector_ik.hpp   the prompt reader (ik_llama.cpp)
src/motor_ik.hpp            the full ik_llama.cpp (cece-ik-servidor), with -mqkv / -muge
src/motor_magnitude.hpp     Cece Gigant Model Motor (cmake/magnitude.cmake builds it)
src/motor_fast.hpp          Cece Gigant Model Fast Motor (cmake/magnitude.cmake builds it inside cece-gigant; cmake/fast/cece.rs is its server, cece_leido.rs keeps what it has read,
                            cece_cpu.rs its AVX-512 sums, cece_copia.rs the words it copies ahead, cece_ritmo.rs the talk between the card and the CPU, cece_almacen.rs the experts in the RAM, cece_tarjeta.rs the choice of the fastest program for each matrix in the card, cece_banco.rs a benchmark of those programs (only in the engine built on its own), and cece_prueba.rs the --check;
                            suelto/ builds only this engine, in minutes, to measure it: .github/workflows/motor.yml)
src/al_dia.hpp              Cece keeps itself up to date (.github/workflows/fast-al-dia.yml does the same with the fast engine)
src/velocidades.hpp         how fast each engine writes each model on this computer
src/repos.hpp · repos_poner.hpp   plugins and skills from GitHub (the work is in rust/)
src/motor_remoto.hpp        cloud models: how each one is asked, retries, and passing on to another
src/proveedores.hpp         the companies (and your own), their keys and their models
src/uso_ia.hpp              Cloud Auto: what's used of each plan, their limits, and who to ask
src/herramientas_nube.hpp   the tools as each company wants them (function calling)
src/notas.hpp               what the AI notes down about you by itself
src/nvrtc.hpp               NVIDIA's library for Cece Gigant Model Motor with CUDA (only if Vulkan can't)
src/servidor.hpp            cece serve: API, panel, agents, RAG, API keys
src/claves_api.hpp          local API keys (SHA-256, constant-time compare)
src/integrar.hpp            Claude Code, Codex, OpenCode, Aider, Continue
src/movil.hpp               the phone server (port 8090)
src/medios.hpp              videos, music, photos and files (panel and phone)
panel/                      the panel; movil.html is what the phone adds to it
src/plan.hpp                the cook/helper/runner/pantry split
src/util.hpp                console, processes, paths, loop guard
android/                    the Android app
rust/                       🦀 what's already in Rust (see RUST.md)
lector-ik/                  cece_ik library: a pinned ik_llama.cpp commit, built apart from llama.cpp
nucleo/                     🧠 the own engine (cece-nucleo library): GGUF, quantization, CPU/Vulkan kernels,
                            models, kitchen, guesser, tokenizer, chat; AVISOS.md lists what was copied
```

## Tested and not tested

**Automatic tests on Windows, macOS and Linux (x64) and Windows/Linux ARM64** (`.github/workflows/pruebas.yml`): the real
installers, then `pruebas/probar.py`: commands (English and Spanish), folders and migration, every built-in plugin,
chatting with every engine, the own engine against llama.cpp, the mixed engine, the same text with and without
speculative, the guesser, settings, the API with keys, the integrations, the phone server, the loop guard and more.
The tiny test models are on the `datos-pruebas` branch.

**Not tested:** real GPUs with CUDA, ROCm, SYCL or Metal; real downloads and big models (Hugging Face is blocked from the
build machine; downloads were tested against a server that imitates its API); Termux on a real phone (the install path
is checked with shellcheck and the build on Linux ARM64).
