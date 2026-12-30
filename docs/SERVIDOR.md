# 🌐 `cece serve`: the local AI server

Back to the [README](../README.md).

```bash
cece serve                          # the default model, on http://127.0.0.1:8080
cece serve qwen3.6-35b-a3b --parallel 4 --open
cece api-keys create laptop         # a key for another computer…
cece serve --host 0.0.0.0           # …then listen on your network (keys required)
```

| Option | What it does | Setting (`cece settings …`) |
|---|---|---|
| `--port N` | port (8080) | `servir-puerto` |
| `--host IP` | address; outside `127.0.0.1` it needs `--key` or keys from `api-keys` | `servir-host` |
| `--key X` | clients send `Authorization: Bearer X` or `x-api-key: X` (also `CECE_API_KEY`) | `servir-clave` |
| `--parallel N` | 🚦 chats at once with the own engine (continuous batching) | `servir-paralelo` |
| `--modelos-a-la-vez N` | local models loaded at once (1) | `servir-modelos` |
| `--ram-contextos GB` | RAM for the per-chat context cache (a third of the free RAM) | |
| `--open` | opens the panel in the browser | |

The usual engine options work too (`--engine`, `--vram`, `--ram-expertos`, `--context`…).

## 🔑 API keys

| Command | What it does |
|---|---|
| `cece api-keys` | list (name, prefix, created, last used; never the key) |
| `cece api-keys create NAME` | makes a key `cece-…` and shows it **once** |
| `cece api-keys revoke ID` | revokes it at once (no restart) |

Also in the panel: **API keys**. Only a SHA-256 hash is stored (`UserAndChats/claves-api.json`) and keys are
compared in constant time. From this computer (`127.0.0.1`) the API needs no key unless `--key` was given.

## API

| Route | Compatible with | Notes |
|---|---|---|
| `GET /v1/models` | OpenAI / Anthropic | installed models, `auto`, API-key models and `agente:…` |
| `POST /v1/chat/completions` | OpenAI Chat Completions | `stream`, `tools`, `tool_choice`, `reasoning_effort`, `stop`, `max_tokens`, `temperature`, `top_p`, `presence_penalty`, `stream_options.include_usage` |
| `POST /v1/responses` | OpenAI Responses (Codex) | `instructions`, `input`, `function` and `custom` tools, `reasoning.effort`, `stream` |
| `POST /v1/messages` | Anthropic Messages (Claude Code) | `system`, `text`/`tool_use`/`tool_result` blocks, `tools`, `thinking`, `stop_sequences`, `stream` |
| `POST /v1/messages/count_tokens` | Anthropic | |
| `GET /health` | | status (`ok` or `stopping`), loaded models, requests running and capacity |
| `GET /metrics` | Prometheus | requests, rejected, tokens, batch, guesser, contexts in RAM, CPU, RAM and VRAM (needs a key from other computers) |

**Which model answers.** The name the client sends: an installed model, `provider:model` (by API key), `agente:NAME`
(its instructions and model), `auto` (the router picks) or `cloud:auto` (the best of your cloud keys that has room, see the README). An unknown name (e.g. `claude-sonnet-…` from Claude Code or
`gpt-5` from Codex) uses the default model, so those tools work without touching their model list.

**Tools.** Local models don't share one way of calling functions, so tools are described in the instructions in the
Hermes/Qwen format (`<tool_call>{"name": …, "arguments": …}</tool_call>`) and the answer is turned into `tool_calls`
(OpenAI), `tool_use` (Anthropic) or `function_call` (Responses). What comes back (`tool`, `tool_result`,
`function_call_output`) reaches the model as `<tool_response>`.

**Sampling.** Each model family gets its recommended sampling unless the client sends its own `temperature`: Qwen 3.x/4
use temp 0.7, top_p 0.8, top_k 20 and presence penalty 1.5 (thinking: temp 1.0, top_p 0.95; with tools, for coding:
presence 0). That and the loop guard stop the "it keeps repeating the same thing" problem.

**👁 Images.** In `/v1/chat/completions` (`image_url` with `data:`), `/v1/messages` (`image` in base64, also inside
`tool_result`) and `/v1/responses` (`input_image`). They're saved in `UserAndChats/adjuntos` and reach the model as an
image if it sees; otherwise, as a note. `http(s)` URLs aren't downloaded: send base64.

**Reasoning.** `reasoning_effort` / `reasoning.effort` / `thinking.budget_tokens` map to the usual levels (`none` → no,
`low` → bajo, `medium` → medio, `high` → alto, `xhigh` → extra). The reasoning comes out as `reasoning_content`
(OpenAI), `thinking` blocks (Anthropic, if asked) or `reasoning`.

## 🧩 Connecting coding tools

```bash
cece integrate                  # the list (installed? connected?)
cece integrate --auto           # connect every installed one as an extra option (the installer does this)
cece integrate codex --write    # just one
```

| Tool | What `--auto` does | Their default |
|---|---|---|
| Claude Code | a `cece-claude` launcher (sets `ANTHROPIC_BASE_URL` for that run) | untouched |
| Codex | `[model_providers.cece]` + `[profiles.cece]` in `~/.codex/config.toml`, and a `cece-codex` launcher (`codex --profile cece`) | untouched |
| OpenCode | a `cece` provider in `~/.config/opencode/opencode.json` | untouched (no `model` set) |
| Aider | a `cece-aider` launcher | untouched |
| Continue | `~/.continue/config.yaml` only if you have none | untouched |
| Cline, Roo Code… | «OpenAI compatible» provider with `http://127.0.0.1:8080/v1` | |

Before changing a file it keeps a copy (`….before-cece`). Running it twice changes nothing.

## Engine

- **⚡ Which engine.** See the README table. A model that doesn't fit in the free GPU + RAM (10 % margin, measured when loading
  it) goes to Cece Gigant Model Motor by itself with `auto`, `mixto`, `gigant` and `ik`, if it has experts or an Engram table and there's a
  graphics card; otherwise ik_llama.cpp and the own engine run it from the SSD. `cece`, `llama` and `gigant-only` are
  respected as they are. ik_llama.cpp starts with its lossless fast paths (`-mqkv`, and `-muge` for MoE); if a model refuses
  them, or it doesn't fit in RAM (they copy it there), it starts without (`CECE_IK_SIN_ATAJOS=1` turns them off).
- **📦 Containers (Linux).** The memory limit of the container (cgroup v1 and v2) counts as the computer's RAM.
- **✂ `max_tokens` is a limit**, also when the reasoning uses it up: the answer ends with `length`.
- **🏁 Cece Gigant Model Fast Motor** (`cece-gigant fast …`, in the same program as Cece Gigant Model Motor, with a server of its own). With `auto`, `gigant` and
  `gigant-only`: an MoE of `qwen4exp`, `qwen35moe`,
  `qwen3moe` or `lfm2moe` that fits in GPU + RAM (at least 60 % of it) but not in the graphics card alone, one dedicated card with Vulkan (with an integrated one also chosen, it uses the dedicated one), no vision asked for, and one chat at a
  time. If it can't, another way or engine goes on, and it isn't tried again with that model for a week (`--engine gigant-fast` is only it: if it can't, it says why and nothing else goes on). It answers one request at a time and ignores `min_p` and
  `presence_penalty`. `cece dflash MODEL` gets its drafter for Qwen4 35B A3B (790 MB). Its «Turbo» for DeepSeek isn't used: it replaces experts with
  approximations and repairs the text afterwards.
  - **What makes it fast** (`cmake/fast/`): a format for each part of an expert, `Q2_K` and `Q3_K` in the card and in the CPU, AVX-512 (`cece_cpu.rs`; `LMX_NO512=1` turns it off) and
    copying ahead from the chat without a drafter (`cece_copia.rs`; `timings` brings `draft_n` and `draft_n_accepted`). `cece-gigant fast --check --port 0 --model FILE.gguf` checks it on your card.
  - **📌 What's already read** (`cece_leido.rs`; `--keep FOLDER`, which is `fast/leido`): the state of the model after the fixed part of the instructions (`i-….bin`, up to 8) and after each chat (`c-CHAT.bin`, up to 12, 4 GB in all). It's
    used only if the new prompt starts with exactly the same tokens. Cece sends `cece_base` (how many bytes of the system message never change; without it, all of it), `cece_chat`, `cece_errand` (the title or the notes: afterwards the chat
    goes on from where it was) and `cece_no_think` (answer without thinking, with the same effort line). `POST /forget {"chat": "…"}` deletes one («*»: all). `cache_prompt: false` uses none of it. Requests of other programs keep only their
    instructions, never the conversation.
- **📈 Which engine is faster here:** `perfiles/velocidades.json`, noted with every answer and with `bench`.
- **📝 Logs:** `registros/ik-servidor.log`, `registros/gigant.log`, `registros/gigant-fast.log`.
- **📖 Engram dictionary.** What clients write, the model's answers, agent tool results and documents are learned in
  `engram/` and any model uses it as a draft. `cece settings engram no` turns it off.
- **🧠 Per-chat context cache.** Each chat keeps its K/V memory in RAM while another one is served; when it comes back,
  only the new part is read.
- **🚦 Continuous batching (`--parallel N`, own engine).** Up to N chats at once: weights are read once for all of them.
  Same tokens as one at a time. Measured here (2 cores, 1 GB MoE): 3 at once give ~111 tok/s in total vs ~61.
- **🚥 Reliability.** Over `--cola N` requests per model (32) it answers `503` with `Retry-After`; if the client leaves,
  its work is cut; Ctrl+C or SIGTERM stops cleanly.

## Agents

`UserAndChats/agentes.json` (also from the panel):

```json
{
  "espacio": "",
  "router_automatico": true,
  "router": [{"palabras": ["python", "bug"], "modelo": "qwen3-coder-30b"}],
  "agentes": [
    {"nombre": "programador", "descripcion": "Writes, runs and fixes code", "modelo": "auto",
     "sistema": "…", "nivel": "medio", "herramientas": ["ejecutar_codigo", "leer_archivo", "escribir_archivo"],
     "aprobar": "auto"}
  ]
}
```

| Tool | What it does | Permission |
|---|---|---|
| `ejecutar_codigo` | Python, JavaScript, Bash or PowerShell, 60 s at most | 🔐 |
| `leer_archivo` · `listar_archivos` · `buscar_en_archivos` | in the work folder | |
| `escribir_archivo` | in the work folder | 🔐 |
| `buscar_documentos` | RAG over your documents | |
| `recordar` | long-term memory | |
| `mini_agentes` | up to six helpers, each with one part of the work and a clean conversation (Standard and Plan sessions) | |
| `delegar` | hands part of the work to another agent | |
| `plugins` | all your plugins | 🔐 |
| `generar` · `comprimir` | pictures, audio, videos and PDFs · makes and opens `.zip`, `.gz`, `.tar` and `.tar.gz` (Standard sessions) | 🔐 |
| `equipo` | 🤖 drives the whole computer (screen, mouse, keyboard, apps, browser, terminal, files) and creates images, audio, videos and PDFs | — |

**🤖 The `operador` agent** (built in, with `equipo`) is agent mode in the panel. By default it doesn't ask for permission;
with `cece settings permissions ask` the panel (or the phone) asks before each action. With `ask` and `admin` it can also run
administrator commands, each one confirmed in the system's own prompt on the PC (none if Cece was opened as administrator;
the phone then has no console, apps or agents; `CECE_MOVIL_ADMIN=1` allows them). To stop it: mouse to the top-left corner.

🔐 = the panel asks first («Yes», «Yes to all» or «No») unless the agent has `"aprobar": "auto"`. Running code is **not**
isolated from the rest of the computer: it runs as your user.

## Documents (RAG)

From the panel: a folder or file on this computer, or pasted text. Split into ~900-letter chunks and searched with BM25,
offline. Reads text, Markdown, code, CSV/JSON/YAML, HTML and PDF (with `pdftotext`).

## 🔒 Security

- It only listens on `127.0.0.1` unless you give another address, and then it requires a key.
- The **panel API** (`/api/…`) only works **from this computer** and with the token the panel gets when it loads: the token
  is never sent to another device (opening the panel from the network shows a notice), and a web page you visit can't
  read it. The `Host` header is checked (against DNS rebinding) and POSTs must be JSON.
- API keys: hashed, compared in constant time, revocable at once.
- `POST /api/actualizar` (panel only) runs the official installer from this repository; `POST /api/apagar` stops cleanly.
- Downloads run `cece install` with checked names or links (letters, digits and `.-_:/+@`; what follows a `?` is removed from Hugging Face links).

## 🌍 Tunnels

`cece tunnel home` (your network, port 8095) and `cece tunnel internet` (SSH), or 🌍 Tunnels in the panel, with cece open. The panel shows what the other
device sees: it asks for the page through the tunnel's own address, so if it's there, it works.

What comes through an SSH tunnel looks like it comes from this computer, which cece trusts. That's why a tunnel leads to a door of its own:

| What comes in | What it needs |
|---|---|
| the phone page | the key of the tunnel (160 bits, new every time; ten wrong ones stop it for a minute) and then a paired device |
| `/v1/models`, `/v1/chat/completions`, `/v1/responses`, `/v1/messages` | an API key (`cece api-keys create NAME`), even if at home it needs none |
| the panel, `/health`, `/metrics` and everything else | never gets in |

- **With a server of yours** (`--server user@host`, with your SSH key) it's only reachable from inside that server, and nobody in between can read it. From another
  device: `ssh -N -L 8095:127.0.0.1:8095 user@host`, or put an HTTPS web server in front.
- **With a free service** (`--service localhost.run|pinggy|serveo`) you get a public HTTPS address, but the HTTPS ends on their servers: they could read it. They
  don't get your SSH keys or settings.
- From the Internet the console, the apps and the agents that control the PC are off, unless you add `--control`.
- `--minutes N` closes it by itself (480; 0: when you close it). At home the traffic is plain HTTP: anyone who controls your network could read it.

## 📱 The phone server (port 8090, on your home network)

A second server, only for paired phones (see the README). Without the `cece_movil` cookie (`HttpOnly`,
`SameSite=Strict`) or the `X-Cece-Movil` header of a paired phone it only answers `/movil` (the page), its icon, the
Android app — `/app` (the page to install it), `/movil/app.json` (`{hay, version, bytes}`) and `/movil/cece.apk` — and
`POST /movil/vincular {"codigo", "nombre"}`. After 5 wrong codes pairing pauses
(1 min, doubling up to 1 h).

| Route | What |
|---|---|
| `GET /api/estado`, `/api/modelos`, `/api/chats`… · `POST /api/chat`, `/api/modelos/defecto`, `/api/respuesta`… | the panel's, forwarded to `127.0.0.1` with its token |
| `GET /api/movil/yo` · `POST /api/movil/salir` | who am I · unpair this phone |
| `GET /api/movil/apps` · `POST /api/movil/abrir {"abrir"}` | PC apps · open one (or a site) |
| `POST /api/movil/consola {"orden", "shell"}` | a command (`cd` changes that phone's folder) |
| `GET /movil/hola?reto=` | is Cece there? With `reto`, one `sha256("cece-movil\|" + reto + "\|" + key)` per paired phone: the app knows it's its computer without sending the key |
| `GET /api/movil/biblioteca?ruta=` · `GET /movil/archivo?ruta=` (with Range) | list · view or play. `ruta` is in the library, or `pc:/a/full/path` in the computer |
| `GET /movil/hecho/ID` (with Range; `?descargar=1`) | something the AI made in a session. The IDs come in the `hecho` events of `/api/chat` and in `hechos` of `GET /api/chats/ID`; only what is noted there can be read |
| `GET /api/movil/sitios` · `GET /api/movil/videos` | the computer's places (Desktop, Downloads, disks…) · all its videos, with where you left them |
| `GET /api/movil/info?ruta=` · `GET /movil/miniatura?ruta=` · `POST /api/movil/posicion {"ruta", "t", "dura"}` | length, tracks, subtitles · a picture · where you are |
| `POST /api/movil/biblioteca/subir?ruta=` (multipart) · `/carpeta` · `/borrar` | upload · new folder · to the trash (only in the library) |
| `GET /movil/ver?ruta=&t=&alto=&sonido=&copia=` · `GET /movil/subtitulos?ruta=` | converted on the fly from second `t` (`copia=1`: only the container) · WebVTT subtitles |

`pc:` paths need control of the computer (not from the Internet tunnel without `--control`), and never show Cece's own data. The panel (port 8080) has
the same media routes, only for its own page. A `POST` with the header `X-Cece-Vez: <any id>` is done once: if it's repeated, 409.

The PC takes the app from the release `android-latest` of this repository (`cece-apk.json` says its version and SHA-256), at most
every 6 hours and only when the phone or the panel asks for it, and keeps it in `<data>/app-android`. `CECE_APK_URL` changes the
place, for example for an app built by you (`android/compilar.sh`).

On an Android phone's own storage (Termux) the library shows the phone's folders (DCIM, Download, Movies…) and never
deletes them.

In the PC panel: `GET /api/movil` (address, code, QR, phones, network and firewall), `POST /api/movil/codigo`,
`POST /api/movil/quitar {"id"}` and `POST /api/movil/firewall` (Windows: adds the rule; needs administrator).

## Other panel routes (new in 4.10)

| Route | What |
|---|---|
| `GET /api/integraciones` · `POST /api/integraciones/conectar {"id"}` | coding tools: installed / connected · connect one |
| `GET /api/claves-api` · `POST /api/claves-api {"nombre"}` · `POST /api/claves-api/borrar {"id"}` | API keys |
| `GET /api/claves` · `POST /api/claves {"accion", "proveedor", …}` | cloud keys: `poner` · `quitar` · `probar` · `modelo` · `nueva {"nombre", "url", "clave", "modelo", "forma"}` (any other company) |
| `GET /api/nube` · `POST /api/nube {"relevo", "orden", "usar": {"groq": true}}` | Cloud Auto: how it's set, and who would be asked now (with what's used of each plan) |
| `GET /api/tuneles/vista?cual=casa\|internet` | the page another device gets, asked for through the tunnel itself |
| `POST /api/actualizar` | update engine, app and panel |

## Not tested here

With real Claude Code, Codex, OpenCode or VS Code: their API formats were tested end to end with requests like theirs and
a fake model that calls tools. Cece Gigant Model Motor and the full ik_llama.cpp with a real model and CUDA: here only with the CPU
and random-weight test models. Cece Gigant Model Fast Motor with a real graphics card and a real model: here its numbers were compared with llama.cpp's
(identical) with small random-weight models, on the CPU. On a simulated card, only what Cece adds: the experts, format by format, and going back
after words that were proposed and rejected. The speeds its authors give haven't been checked.
