<div align="center">

<img src="docs/cece-icono.png" width="96" alt="Cece">

# 👨‍🍳 cece-local-ai-run

**A local AI runtime: huge models on your own PC, fast, without expensive hardware.**

Own C++ engine · OpenAI- and Anthropic-compatible API · web panel · agent that drives the computer · Windows, macOS, Linux, ARM64 and Android

[![Tests](https://github.com/cece131015-ctrl/cece-local-ai-run/actions/workflows/pruebas.yml/badge.svg)](https://github.com/cece131015-ctrl/cece-local-ai-run/actions/workflows/pruebas.yml)
![Version](https://img.shields.io/badge/version-6.11.0-blue)
![Systems](https://img.shields.io/badge/Windows%20%7C%20macOS%20%7C%20Linux%20%7C%20ARM64%20%7C%20Android-informational)
[![License](https://img.shields.io/badge/license-MIT-green)](LICENSE)

</div>

---

## ⚡ Install

**🪟 Windows** (PowerShell, x64 or ARM64):

```powershell
irm https://raw.githubusercontent.com/cece131015-ctrl/cece-local-ai-run/main/instalar-web.ps1 | iex
```

**🐧 Linux · 🍎 macOS · 🤖 Android (Termux)** (x64 or ARM64):

```bash
curl -fsSL https://raw.githubusercontent.com/cece131015-ctrl/cece-local-ai-run/main/instalar-web.sh | bash
```

- **🪟 Windows x64: about 5 minutes** (it depends on your connection). It downloads Cece ready to use, with every engine and
  Cece Gigant Model Motor inside; with an NVIDIA, CUDA too. Nothing to compile and no Visual Studio.
- **🐧 🍎 🤖 and Windows on ARM:** it installs whatever is missing (compiler, CMake, Git, Vulkan) and builds everything: from
  20 minutes to more than an hour.

Both add the short alias **`cece`**, and running it again updates everything. To build it on Windows too, for your exact CPU and
graphics card: `$env:CECE_COMPILAR = "1"` before the command.

> [!TIP]
> 🔄 **Updating updates everything:** `cece update program` (or **Settings → Update now** in the panel) updates the
> engine, the app and the web panel, then reopens the app. On Windows you don't even have to: Cece looks for new versions by itself and
> installs them in the background, without closing anything (`cece settings actualizar no` turns it off).

### 🪟🐧🍎 The app: Cece

**Cece** is a window with the panel (no browser needed) on all three systems. It starts the engine by itself, stops it
cleanly when you close it (the context is saved) and only one can be open.

| System | Where it goes | Built with |
|---|---|---|
| 🪟 Windows | Start menu and desktop | WebView2 (the Edge engine in Windows) · tray icon |
| 🐧 Linux | applications menu | GTK + WebKitGTK |
| 🍎 macOS | `~/Applications/Cece.app` | Cocoa + WKWebView |
| 🤖 Android | your phone, from the page `http://YOUR-PC:8090/app` ([or the file](https://github.com/cece131015-ctrl/cece-local-ai-run/releases/tag/android-latest)) | its own app: connects to Cece on your PC |

> [!TIP]
> On Windows, if the build fails with `MSB8066 … 4551`, it's **Smart App Control**: the installer detects it and
> explains what to do (it never changes it for you).

## 🚀 Get started

**🎯 The first time, Cece asks you what you're going to use it for** (programming, chatting, an agent that does things for you, making images and files…), three things at most. With that it recommends
you a model that fits your computer, and leaves the chat ready. Your answer stays on your computer, and you can change it whenever you want: `cece quiz`, or in Settings.

```bash
cece install qwen3.6-35b-a3b   # downloads the quantization that fits your computer
cece install https://huggingface.co/Qwen/Qwen3-4B   # 🔗 or paste the page of any model: it finds its GGUF and the version for your computer
cece settings connections 8    # ⚡ connections at once when downloading a model (6 if you say nothing)
cece plugins                   # 🔌 what the AI can use: switch each one on or off, add others
cece plugins install https://github.com/affaan-m/ECC   # 🐙 plugins and skills from GitHub: just the address
cece voice install             # 🎤 talk to the AI out loud, without Internet (1.3 GB, once)
cece tunnel internet           # 🌍 Cece from anywhere by SSH, with a key («cece tunnel home»: only your network)
cece serve --open              # 🌐 web panel + local API on http://127.0.0.1:8080
cece chat                      # or chat in the terminal
```

Commands and options are in English; the old Spanish names (`instalar`, `servir`, `--motor`…) still work.

## 🧩 How it works

```mermaid
flowchart LR
    P["📝 Your message"] --> IK["⚡ ik_llama.cpp<br/>reads the prompt"]
    IK -->|K/V memory| M["🧠 Own engine<br/>writes the answer"]
    M --> R["💬 Answer"]
    A["🔮 Guesser"] -.->|next layer's experts| C
    subgraph C ["🥫 Expert kitchen"]
        direction TB
        SSD[("💾 SSD")] --> RAM["🧑‍🍳 RAM"] --> GPU["🍳 GPU"]
    end
    C --> M
```

| Engine (`cece settings motor …`) | Who reads the prompt | Who writes the answer |
|---|---|---|
| **`mixto`** ⭐ (mixed) | ⚡ ik_llama.cpp | 🧠 own engine |
| **`gigant`** 🌋 | The three engines: like `mixto`, plus 🌋 Cece Gigant Model Motor for MoE models that don't fit in the graphics card and models with an Engram table or vision | |
| **`gigant-only`** | 🌋 Cece Gigant Model Motor (GPU + RAM, or GPU + RAM + SSD; Engram table on the SSD) | 🌋 Cece Gigant Model Motor |
| **`gigant-fast`** 🏁 | Cece Gigant Model Fast Motor, and nothing else | Cece Gigant Model Fast Motor |
| **`ik`** | ⚡ full ik_llama.cpp | ⚡ full ik_llama.cpp |
| **`cece`** | ⚡ ik_llama.cpp (🧠 own engine with `--reader cece`) | 🧠 own engine |

**🌋 The model doesn't fit in GPU + RAM? Nothing to choose:** with `auto`, `mixto`, `gigant` or `ik`, Cece picks by itself:

| The model that doesn't fit | Runs with |
|---|---|
| With experts (MoE) or an Engram table, and you have a graphics card | 🌋 Cece Gigant Model Motor (GPU + RAM + SSD). If memory is short, it turns off vision and speculative writing by itself |
| Cece Gigant Model Motor doesn't know it or can't load it, it has no experts, or there's no graphics card | ⚡ ik_llama.cpp reads + 🧠 own engine writes, with the rest on the SSD |

`cece settings gigant no` turns it off. It works, but the SSD is much slower than the RAM: expect fewer tok/s.

**🏁 It fits in GPU + RAM (or almost), but not in the graphics card alone?** That's what **Cece Gigant Model Fast Motor** is for:
the most used experts live in the card and the rest in the RAM. It uses the card also with
files that mix formats, `Q2_K` and `Q3_K`, it does its sums with AVX-512, and it writes several words at once when it repeats something. It works with Qwen4 35B A3B, Qwen3.5/3.6 MoE, Qwen3 MoE and
LFM2.5 MoE, and a dedicated graphics card. `auto` and `gigant` try it by themselves; Cece notes how fast each way writes on your computer,
and from then on uses the fastest.

- When two experts are almost tied, it picks the one already in the card, so the text can change a little. Exact: `--precision strict`.
- It doesn't read the same thing twice: the instructions, and your last chats, stay on the disk already read (`cece settings recordar-leido no` turns it off).
- Only this engine, with every model: `cece settings motor gigant-fast` (or Settings → Engine). If it can't open one, it says why instead of going on with another.
- Never this engine: `cece settings fast-motor no`. Windows and Linux on x64.

Models the own engine can't run yet (Gemma 4, Phi…) go to the full ik_llama.cpp (`cece-ik-servidor`). **llama.cpp is
only a backup** for a model nobody else can open.

| Piece | Where | What it does |
|---|---|---|
| 🍳 **Cook** | GPU | Dense weights, K/V memory and the most used experts |
| 🧑‍🍳 **Helper** | RAM | The experts that don't fit on the GPU |
| 🏃 **Runner** | CPU | Brings experts from the SSD and computes at the same time as the GPU |
| 🔮 **Guesser** | CPU | Guesses the next layer's experts (~99.5 %) and fetches them early |
| 🥫 **Pantry** | SSD | The whole model, even if it doesn't fit in RAM |

## 🖐 The AI uses your browser and your apps

In a **Standard** session (and in a chat, if you ask it to), the AI opens a real browser window, searches, reads the results, clicks, types and chooses, and also opens
the apps of your computer, reads what's on their screen and uses them with the mouse and the keyboard. That's how it tries what it makes. With «Asks before
changing» it looks by itself but asks before each click; «Read only» leaves it without hands. `cece settings hands no` turns it off.

**🎁 It also makes things:** pictures, videos, sounds, PDFs, web pages, `.zip`… They come out under the answer, on the computer and on the phone, to see them and download them. A drawing it makes by
itself; for a picture «like a photo» it needs Stable Diffusion on your computer or the key of OpenAI or Google, and for videos, `ffmpeg`.

## ⚙️ Settings: everything in one place

Panel → **Settings** (or `cece settings`):

| Setting | Options |
|---|---|
| 🧠 Engine | `auto` · `mixto` (ik reads + own writes) · `gigant` · `gigant-only` · `gigant-fast` · `ik` · `cece` · `llama` (backup) |
| 📖 Reader | `ik` · `cece` · `auto` |
| 🎮 Graphics card | one, the other or both: `cece gpu` (`cece gpu both`) |
| 💽 Disk | where the models live and run from: `cece disk D:` · `cece disk move MODEL D:` |
| 🔌 GPU backend | `auto` · `cuda` · `nvdriver` (Linux) · `vulkan` · `metal` · `rocm` · `sycl` · `cpu` |
| 🔑 API keys | create, list and revoke keys for the local API |
| 🔐 Agent permissions | `cece settings permissions ask` · `free` · `admin` (see [Two modes](#-two-modes)) |
| 🧹 PC optimizer | on by default (Windows) · `cece settings optimizar no` · `cece settings close discord,chrome` |
| 🔄 Update | engine, app and panel in one click |

### 🎮💽 Which graphics card, which disk

They work with every engine, **Cece Gigant Model Motor too**, and apply from your next message.

| You want | Type (or pick it in **Settings**) |
|---|---|
| See your cards and choose | `cece gpu` |
| One of them | `cece gpu 0` · `cece gpu radeon` |
| Both, sharing the model | `cece gpu both` |
| Back to automatic · CPU only | `cece gpu auto` · `cece gpu none` |
| See your disks (and how fast they read) | `cece disk` · `cece disk --measure` |
| Run the AI from another disk | `cece disk D:` (it offers to move your models) |
| Move just one model | `cece disk move qwen3.6-35b-a3b D:` |

- **Two cards help when the model doesn't fit in one.** If it fits, one is usually faster, and Cece Gigant Model Motor checks it by itself: when it
  opens the model, Cece says how it was shared («RTX 5060 65% + Radeon 780M 35%») or why only one is used.
- **ik_llama.cpp only uses NVIDIA cards.** To share a model with an AMD or Intel one: `--engine gigant-only`.
- **An SSD, better NVMe.** What doesn't fit in the graphics card and the RAM is read from the disk while it writes.

## 🏎️ Speed (token generation)

| What | How |
|---|---|
| ⚡ **ik_llama.cpp fast paths** | merged Q/K/V and merged up/gate experts (lossless): on by default |
| 🏎️ **Repacked weights** (`ik`, CPU) | when the model fits in RAM: **+25 % writing**, +10 % reading (measured: 38 → 48 tok/s) |
| 🧠 **Long chats (64k context)** | the conversation's memory in 8 bits and in order: with 60,000 tokens, **writes 1.9 times faster** (9.6 → 18.7 tok/s) and reads 1.5–1.8 times faster, with a quarter of the RAM (measured, own engine; the text comes out the same) |
| ⚡ **CPUs without AVX-512** | own AVX2 kernels (Ryzen up to Zen 3, Intel N100/N150…): **+18 % reading, +5 to +18 % writing** (measured) |
| 🧹 **PC optimizer** (Windows) | at start and before loading a model, idle programs give back the RAM they don't need, and Cece leaves the power-saving mode. Nothing is closed unless you list it |
| ⚡ **DFlash-2** | a small helper trained for each model guesses the next words and the model checks them: **same text, fewer steps**. Cece finds the one of your model and downloads it by itself |
| 🏎️ **Speculative writing** | always on: DFlash-2 if the model has one; if not, the model's own **MTP draft**, the **Engram dictionary** and what's **used most in the current task** |
| 🎛️ **Right sampling per model** | Qwen 3.x/4 get their recommended sampling (presence penalty 1.5): no more endless repeats |
| 🔁 **Loop guard** | if a model repeats the same lines (even in numbered lists), it's stopped and a copy is kept |

Measured on the test machine (**2 cores, no GPU, 26 GB/s RAM**; on yours: `cece bench`):

| Read a 512-token prompt (1 GB MoE, Q4_K_M) | tok/s | |
|---|--:|---|
| ⚡ **ik_llama.cpp** (default) | **~890** | `████████████████████` |
| 🧠 own engine | 441 | `██████████` |
| 🦙 llama.cpp b12931 | 292 | `███████` |

| Write | tok/s |
|---|--:|
| 1 GB MoE, **3 chats at once** (continuous batching; one at a time: ~61) | ~111 total |
| 1 GB MoE, all in RAM | 64–92 |
| Qwen3.5 hybrid MoE with speculative, repeated text (without it: ~155) | ~285 |
| 8.8 GB mini-Kimi, **bigger than the RAM** (llama.cpp: 7.0) | ~8.6 |

> [!NOTE]
> RAM is the limit here: each token reads hundreds of MB. With a GPU, more cores or faster RAM it goes up.

## 🌐 Local AI server (`cece serve`)

```mermaid
flowchart LR
    subgraph Clients
        VS["VS Code"]
        OC["OpenCode"]
        CX["Codex"]
        CC["Claude Code"]
        PW["🖥️ Web panel"]
    end
    subgraph S ["cece serve · 127.0.0.1:8080"]
        API["/v1/chat/completions<br/>/v1/responses<br/>/v1/messages"]
        R["🧭 Router"]
        AG["🤖 Agents<br/>tools · memory · RAG"]
        L["🚦 Continuous batching<br/>🧠 context cache"]
    end
    VS & OC & CX & CC --> API
    PW --> AG
    API --> R --> L
    AG --> R
    L --> M["🧠 Engines<br/>☁️ API keys"]
```

| | |
|---|---|
| 🔌 **Local API** | **OpenAI** (Chat Completions, Responses) and **Anthropic** (Messages): streaming, tools and reasoning |
| 🔑 **API keys** | `cece api-keys create` (or the panel) makes keys; with keys the API can listen on your network |
| 🧩 **Auto-connect** | if **Claude Code, Codex, OpenCode, Aider or Continue** are installed, the installer connects them as an *extra* option (their default stays): `cece-claude`, `codex --profile cece`… · `cece integrate --auto` |
| 🖥️ **Web panel** | monitor (CPU, RAM, VRAM, tok/s), chat, models, downloads, history, integrations, settings |
| 🤖 **Agents** | coder, researcher, coordinator… they run code and work with files |
| 🐝 **Helpers** | for heavy work, the AI shares it out among up to six helpers like itself and joins what they bring (up to three at the same time with a model by API) |
| 🧠 **Memory** | the AI notes down by itself what's worth remembering about you. You see it, delete it or turn it off in **Memory** |
| 🔒 **What's local stays local** | what you say to a model of this computer, and what it notes down, is never sent to a company, even if you go on with a model by API in the same chat |
| 🧭 **Router** | the `auto` model picks by task (your rules, or code / reasoning / fast) |
| 📚 **RAG** | ask your documents (text, code, PDF) offline |
| 🚥 **Reliable** | `503` + `Retry-After` when busy, clean stop with Ctrl+C, `/metrics` |

Full details (routes, security, agents, tools): [docs/SERVIDOR.md](docs/SERVIDOR.md).

## 💬🤖 Two modes

| Mode | What it does |
|---|---|
| 💬 **chat** (default) | talks with you |
| 🤖 **agent** | **drives your whole computer, live**: sees (or reads) the screen, moves the mouse, types, handles windows, apps, files and web pages, uses the terminal. You choose if it asks first |

| 🔐 What the agent may do (`cece settings permissions …`) | Asks you before each action | Administrator |
|---|:-:|---|
| **`free`** (default) | no | no |
| **`admin`** | no | yes: accept the Windows prompt (or type your `sudo` password) **once, at the start** |
| **`ask`** | yes | each command that needs it, always with the system's own prompt |

The model is the same in all three and keeps its original behavior. In the app and the panel, `admin` shows the Windows
prompt with each administrator command; to skip that, open Cece with «Run as administrator» (the phone then keeps the library and the chat, without console, apps or agents).

```bash
cece agent                        # 🤖 (same as: cece chat --mode agent)
cece agent --carpeta ~/project    # where it works
```

| 🤖 Agent tools | |
|---|---|
| 🖥️ `pantalla` · 👓 `leer_pantalla` | screenshot (the model sees it) · **the screen as text** (buttons, fields, OCR), so models without vision can drive it too |
| 🖱️ `raton` · ⌨️ `teclado` · ⚡ `acciones` | mouse · keyboard and shortcuts · several steps at once with one look at the end |
| 🌐 `navegador` | drives web pages from the inside (Chrome, Edge, Chromium, Brave) |
| 💻 `terminal` · 📄 files · 📁 `archivos` | any command, any folder · read/write/edit · copy, move, delete (to Cece's trash) |
| 🎨 `generar` | **creates images, audio, videos and PDFs** |
| 🗜 `comprimir` | makes and opens `.zip`, `.gz`, `.tar` and `.tar.gz`, with no other program |
| 📷 `camara` · 🪟 `ventanas` · 🚀 `abrir` | webcam photo · windows · open apps, files and sites |

### 🎥 Live

Turn on **🎥 live** in the panel and the AI **watches your screen as it happens**, like a video, while it works in it.

| | |
|---|---|
| 👁 It sees | the screen all the time, also while it acts: it goes on as soon as the app answers, without fixed waits |
| 🗣 You correct it | type (or say, with 🎤 voice) something while it works: it stops, listens and changes course |
| ✋ You go first | if you move the mouse, it waits until you finish |
| 🔒 No photos | frames stay in memory: nothing is saved, neither on the disk nor in the chat |

With a model that can't see, it reads the screen as text. How fast it goes depends on the model and your computer.

> [!WARNING]
> 🛑 **To stop it:** `Ctrl+C`, `Esc` twice (Windows), or move the mouse to the **top-left corner**. 📝 Everything it does is logged in
> `UserAndChats/agente/registro-DATE.txt`.

### 🌐 Internet, by itself

In the chat (panel, phone and terminal) any model can **search the web, open pages and look at images** when the question needs it,
and it gives you the addresses it used. There's a **🌐 web** switch in the panel; `cece settings internet no` turns it off.

| | |
|---|---|
| 🔎 Search | with your own Chrome or Edge, in a window apart with its own profile (no keys). Or your SearXNG: `cece settings buscador https://…`; or a `TAVILY_API_KEY` / `BRAVE_API_KEY` |
| 📄 Read | web pages and PDFs, only public ones: never this computer or your home network |
| 🖼️ Look | images from the internet, if the model can see |

What you search goes to the search engine; the model still runs on your computer.

### 👁 Images, videos, files and your screen

Send an image or a video from the panel, or a 📷 photo or video from the phone, to **any** model. If it was opened without vision, Cece opens it again with
it; if the model can't see at all, another installed one that can describes it, or its text is read (OCR).

| In the chat | What it does |
|---|---|
| `/image photo.png what do you see?` | the image goes to the model |
| `/video clip.mp4 what happens?` | 🎬 frames of the whole video, each with its minute (it doesn't hear the sound; it needs ffmpeg) |
| `/file report.pdf` | text, code, PDF or a whole folder, inside the message |
| `/screen what's wrong here?` | a screenshot, now |
| `/live` | the AI sees the screen as it is each time you talk to it (nothing is saved) |

## 📱 Cece on your phone

```mermaid
flowchart LR
    PH["📱 Android app<br/>or any browser"] -->|Wi-Fi · port 8090 · paired| PC["💻 Cece on the PC"]
    T["🤖 Termux on the phone"] -->|cece serve| PHS["📱 the phone itself<br/>as the server"]
```

1. On the PC, open Cece → **More → 📱 Phone**, with the phone on the same Wi-Fi.
2. **To install the app,** point the phone's camera at the QR of «Install the Android app»: its page downloads it from the PC
   and says what to tap. **To use it in the browser,** the other QR (or the address and the 6-digit code).

The app updates itself from the PC; on an iPhone, the same page explains how to add Cece to the Home Screen.

| On the phone | What it does |
|---|---|
| 💬 Chat · 🎤 Live | the panel of the PC, made for the phone: any model, sessions, projects, tasks on the PC, orders by voice |
| 🎬 Videos | every movie and series of the PC: where you left it, next episode, subtitles, quality; converted while you watch (with the GPU) if the phone can't play it |
| 📂 Files | the library and the PC's folders and disks: watch, listen, download, upload |
| 🖥️ Computer | its screen and mouse, open apps, console (cmd / PowerShell or bash), models |

**📱 The phone as the server:** in [Termux](https://termux.dev), run the Linux install line: it builds natively, points
the library at the phone's storage and starts by itself with Termux:Boot.

> [!NOTE]
> 🔒 Nothing works until paired: a code works once, changes every 10 minutes, and after 5 wrong codes pairing pauses
> (1 min, then 2, 4… up to 1 h). Each phone has its own key, removable from **📱 Phone**. The PC panel itself only
> works on the PC.

## 💭 Reasoning levels

| `no` | `bajo` | `medio` | `alto` ⭐ | `extra` | `max` | `xmax` | `personalizado` |
|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| 0 | 1,024 | 4,096 | 12,000 | 20,000 | 56,000 | no limit + review | `--entrada N --salida N` |

`--think medio` when opening, or `/think medio` in the chat.

## ☁️ Cloud models by API key

```bash
cece keys set openai                    # asks for the key without showing it
cece chat openai:gpt-5.5 --think alto
cece chat anthropic:claude-sonnet-5-5   # also google:… · kimi:… · deepseek:… · groq:…
cece keys model groq                    # choose which of their models to use
```

Also Cerebras, Mistral, OpenRouter, NVIDIA, Cohere, Z.ai, Hugging Face, OpenCode Zen, Ollama Cloud, SiliconFlow and xAI, and **any other** that talks like
OpenAI, Anthropic or Google, with its address: `cece keys add NAME https://api.example.com/v1`. Many have a free plan.

**☁️ Cloud Auto (`cloud:auto`): all your keys as if they were one.** Each message goes to the best AI that has room; when one is full, fails or your message
doesn't fit in its plan, the next one answers. It counts what you use of each and learns its limits from its answers. Set it up in **API keys** in the panel
(the order, which ones take part) or with `cece keys auto`. The ones that only work paying don't take part until you say so. If you choose a model yourself and
it can't answer, another of your AIs does and Cece tells you which; you can switch that off.

Keys live in `UserAndChats/claves.json`, readable only by your user. They never go on the command line.

## ⌨️ Commands

| Command | What it does |
|---|---|
| `serve [model] [--parallel N] [--open]` | 🌐 web panel and local API |
| `chat [model]` · `agent` | chat · agent mode |
| `install <model>` · `models` · `chats` | from the catalog, `hf:user/repo:QUANT` or your own `.gguf` · installed · saved |
| `bench [model]` | measure tok/s |
| `settings [key value]` | defaults (engine, reader, backend…) |
| `integrate --auto` · `api-keys` · `keys` | connect coding tools · local API keys · cloud keys |
| `gpu [0\|both\|auto]` · `disk [D:]` | 🎮 choose the graphics card · 💽 choose the disk and move models |
| `computer` · `gpus` | what it sees and uses · drivers |
| `dflash MODEL` | ⚡ download the DFlash-2 of a model you already have |
| `optimize` | 🧹 free RAM now and see which programs use the graphics card |
| `update program` | update engine, app and panel |

**In the chat:** `/new` · `/chats` · `/open N` · `/delete N` · `/think LEVEL` · `/compact` · `/remember` · `/memory` ·
`/forget` · `/system TEXT` · `/image` · `/video` · `/file` · `/screen` · `/live` · `/help` · `/quit`.

## 🖥️ Any GPU, any CPU

| Hardware | Uses |
|---|---|
| NVIDIA RTX 20 to 50 | CUDA or Vulkan; on Linux also CUDA on nvdriver (asks first) |
| AMD Radeon and integrated | Vulkan (ROCm optional) |
| Intel Arc and Iris Xe | Vulkan (SYCL optional) |
| Apple M1 to M4 | Metal |
| ARM64 (Windows on ARM, Linux ARM, Android) | CPU built natively (Vulkan where there's an SDK) |
| No GPU | CPU (picks SSE4.2, AVX2, AVX-512… by itself) |

## 📁 Where things are saved

| System | Folder |
|---|---|
| Windows | `%LOCALAPPDATA%\cece-local-ai` |
| macOS | `~/Library/Application Support/cece-local-ai` |
| Linux / Termux | `~/.local/share/cece-local-ai` |

Inside: `Modelos/` (the GGUF files), `UserAndChats/` (chats, memory, context, keys, settings) and `engram/` (the
dictionary, at most 16 MB).

## 🗂️ The code

```text
src/          the program: commands, chat, engines, server, agent, phone server
panel/        🖥️ the web panel (built into the program)
rust/         🦀 what's already in Rust ([the plan](docs/RUST.md))
nucleo/       🧠 the own engine: models, CPU, GPU, kitchen, guesser
lector-ik/    ⚡ prompt reading with ik_llama.cpp
android/      📱 the Android app (WebView, no Gradle)
plugins/      🔌 built-in plugins
pruebas/      ✅ the tests
```

## ✅ Tests

Every change is tested on Windows, Linux and macOS (x64) plus Windows and Linux on ARM64: install, chat with every
engine, the app, the API and its keys, ik_llama.cpp reading, the same text with and without speculative, the agent,
vision, the phone server, plugins and more.

```bash
python pruebas/probar.py --modelos <folder with the test GGUFs>
```

---

<div align="center">

📜 [Changelog](docs/CAMBIOS.md) · 🌐 [Server](docs/SERVIDOR.md) · 📖 [Details](docs/DETALLES.md) · 🔌 [Plugins](docs/PLUGINS.md) ·
⚖️ [License](LICENSE) · [Notices](nucleo/AVISOS.md)

</div>
