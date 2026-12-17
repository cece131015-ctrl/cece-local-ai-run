<div align="center">

<img src="docs/cece-icono.png" width="96" alt="Cece">

# 👨‍🍳 cece-local-ai-run

**Entorno de ejecución de IA local: modelos gigantes en tu PC, rápidos y sin un equipo caro.**

Motor propio en C++ · API compatible con OpenAI y Anthropic · panel web · agente que controla el equipo · Windows, macOS y Linux

[![Pruebas](https://github.com/cece131015-ctrl/cece-local-ai-run/actions/workflows/pruebas.yml/badge.svg)](https://github.com/cece131015-ctrl/cece-local-ai-run/actions/workflows/pruebas.yml)
![Versión](https://img.shields.io/badge/versi%C3%B3n-4.4.0-blue)
![Sistemas](https://img.shields.io/badge/Windows%20%7C%20macOS%20%7C%20Linux-informational)
[![Licencia](https://img.shields.io/badge/licencia-MIT-green)](LICENSE)

</div>

---

## ⚡ Instalar

**🪟 Windows** (PowerShell):

```powershell
irm https://raw.githubusercontent.com/cece131015-ctrl/cece-local-ai-run/main/instalar-web.ps1 | iex
```

**🐧 Linux · 🍎 macOS:**

```bash
curl -fsSL https://raw.githubusercontent.com/cece131015-ctrl/cece-local-ai-run/main/instalar-web.sh | bash
```

Instala lo que falte (compilador, CMake, Git, Vulkan; con una NVIDIA, también CUDA), compila y deja el alias **`cece`**.
Volver a lanzarla lo actualiza todo.

### 🪟 La app: Cece

En Windows queda **Cece** en el menú Inicio (y en el escritorio): una ventana con el panel, sin navegador. Arranca el
motor sola, lo para de forma ordenada al cerrarla (guarda el contexto) y tiene su icono en la bandeja (abrir en el
navegador, carpeta de modelos, registro del motor, reiniciar). Desde la terminal: `cece app`. En Linux y macOS,
`cece app` abre el panel en una ventana propia de Chrome, Chromium o Edge.

| La app | Qué hace |
|---|---|
| Doble clic en **Cece** | arranca el motor y abre el panel en su ventana (si ya estaba abierta, la trae delante) |
| Cerrar la ventana | para el motor de forma ordenada |
| Icono en la bandeja | abrir · panel en el navegador · carpeta de modelos · registro del motor · reiniciar · salir |
| Ya hay un `cece servir` en el 8080 | lo usa (no arranca otro) y no lo para al salir |

> [!TIP]
> En Windows, si la compilación falla con `MSB8066 … 4551`, es el **Control inteligente de aplicaciones**: el
> instalador lo detecta y explica qué hacer (no lo cambia por ti).

## 🚀 Empezar

```bash
cece instalar qwen3.6-35b-a3b   # baja la cuantización que cabe en tu equipo
cece servir --abrir             # 🌐 panel web + API local en http://127.0.0.1:8080
cece chat                       # o conversa en la terminal
```

## 🌐 Entorno de IA local (`cece servir`)

```mermaid
flowchart LR
    subgraph Clientes
        VS["VS Code"]
        OC["OpenCode"]
        CX["Codex"]
        CC["Claude Code"]
        PW["🖥️ Panel web"]
    end
    subgraph S ["cece servir · 127.0.0.1:8080"]
        API["/v1/chat/completions<br/>/v1/responses<br/>/v1/messages"]
        R["🧭 Router"]
        AG["🤖 Agentes<br/>herramientas · memoria · RAG"]
        L["🚦 Lote continuo<br/>🧠 caché de contexto"]
    end
    VS & OC & CX & CC --> API
    PW --> AG
    API --> R --> L
    AG --> R
    L --> M["🧠 Motor propio · llama.cpp<br/>☁️ API keys"]
```

| | |
|---|---|
| 🔌 **API local** | Compatible con **OpenAI** (Chat Completions y Responses) y **Anthropic** (Messages): streaming, herramientas y razonamiento |
| 🧩 **Integraciones** | `cece integrar claude-code\|codex\|opencode\|vscode --escribir` deja cada herramienta apuntando aquí |
| 🖥️ **Panel web** | Monitor (CPU, RAM, VRAM, tok/s), chat con streaming, modelos y cuantizaciones, descargas, historial, ajustes |
| 🤖 **Agentes** | Programador, investigador, coordinador (reparte entre los demás)… Ejecutan código y trabajan con archivos **con tu permiso** |
| 🧭 **Router** | El modelo `auto` elige según la tarea (tus reglas, o código / razonar / rápido) |
| 📚 **RAG** | Consulta tus documentos (texto, código, PDF) sin internet |
| 🚦 **Lote continuo** | `--paralelo N`: varias conversaciones escriben juntas; los pesos se leen una vez para todas |
| 🧠 **Memoria K/V que crece** | cada conversación ocupa lo que usa (32k de contexto: −1 GB al abrir) y copia el prefijo que ya leyó otra |
| 🚥 **Fiable** | `503` + `Retry-After` si hay demasiadas, corta lo de quien se va, parada ordenada con Ctrl+C, `/metrics` |
| 🧠 **Caché de contexto** | Cada conversación guarda su memoria K/V: al volver, solo se lee lo nuevo |

Todo el detalle (rutas de la API, seguridad, agentes, herramientas): [docs/SERVIDOR.md](docs/SERVIDOR.md).

## 🧩 Cómo funciona

| Modelo | Quién lo calcula |
|---|---|
| Lo que sabe el motor propio | ⚡ ik_llama.cpp **lee** el prompt → 🧠 el motor propio **escribe** |
| Lo demás (Qwen4, Gemma 4, Phi…) o con visión | ⚡ **ik_llama.cpp entero** (`cece-ik-servidor`, en tu equipo y solo para el programa) |
| Si ik_llama.cpp no puede, o `--precision estricta` | llama.cpp (respaldo) |

Elegirlo a mano: `--motor ik`, `--motor cece`, `--motor llama` (o `cece config motor ik`).

```mermaid
flowchart LR
    P["📝 Tu mensaje"] --> IK["⚡ ik_llama.cpp<br/>lee el prompt"]
    IK -->|memoria K/V| M["🧠 Motor propio<br/>escribe la respuesta"]
    M --> R["💬 Respuesta"]
    A["🔮 Adivino"] -.->|expertos de la capa siguiente| C
    subgraph C ["🥫 Cocina de expertos"]
        direction TB
        SSD[("💾 SSD")] --> RAM["🧑‍🍳 RAM"] --> GPU["🍳 Gráfica"]
    end
    C --> M
```

| Pieza | Dónde | Qué hace |
|---|---|---|
| 🍳 **Cocinero** | Gráfica | Pesos densos, memoria K/V y los expertos más usados |
| 🧑‍🍳 **Ayudante** | RAM | Los expertos que no caben en la gráfica |
| 🏃 **Pasaplatos** | CPU | Trae expertos del SSD y calcula a la vez que la gráfica |
| 🔮 **Adivino** | CPU | Adivina los expertos de la capa siguiente (~99,5 %) y los trae antes de que se pidan |
| 🥫 **Despensa** | SSD | El modelo entero, aunque no quepa en la RAM |

## ✨ Qué trae

| Qué | En una línea |
|---|---|
| 🧠 **Motor propio** | Qwen 2/3/3.5/3.6, Qwen3 MoE, Qwen3-Next, DeepSeek/Kimi (MLA), Llama, Mistral, Mixtral |
| ⚡ **Lectura con ik_llama.cpp** | Lee todos los tokens del prompt; el motor propio escribe todos los de la respuesta (Windows, Linux y Mac con Apple Silicon) |
| ⚡ **ik_llama.cpp entero** | Lo que el motor propio aún no sabe (Qwen4, Gemma 4…) lo **lee y escribe ik_llama.cpp**, con la gráfica, su visión y su especulativa (MTP o DFlash). llama.cpp queda de respaldo |
| 👁 **Visión** | Imágenes, archivos, PDF y la **pantalla en directo**: `/imagen`, `/archivo`, `/pantalla`, `/directo` o arrastrar el archivo a la terminal; 📎 y 🖥 en el panel; imágenes por la API. Al instalar un modelo con visión se baja también su `mmproj` |
| 🏎️ **Escritura especulativa** | Siempre activa: lo **más usado en la tarea actual** y **borrador propio** (el mismo modelo con menos expertos). El texto sale igual |
| 🔮 **Adivino** | Trae los expertos antes de tiempo; lo mal adivinado que aún no se leyó, ya no se lee |
| 🤖 **Modo agente** | La IA controla tu equipo (pantalla, ratón, teclado, apps, terminal) para programar y probar (abajo) |
| 💭 **Niveles de razonamiento** | De `bajo` a `xmax`, y `personalizado` con tus tokens de entrada y salida |
| 🗜️ **Compactación** | Al llenarse el contexto, el modelo resume lo antiguo (método de Hermes Agent) en vez de olvidarlo |
| ⚡ **Contexto en la RAM** | Al cambiar de chat queda en la RAM; al cerrar, en el disco. No se vuelve a leer |
| ☁️ **API keys** | OpenAI, Anthropic, Google, Kimi y DeepSeek, con los mismos niveles |
| 🔌 **Plugins** | Herramientas para la IA en cualquier lenguaje; siempre pregunta antes de usarlas |
| 🧠 **Memoria** | `/recordar` lo que quieras, para todos los chats y modelos |
| 🎯 **Precisión estricta** | `--precision estricta`: el mismo texto que llama.cpp |
| 🦣 **Modelos gigantes** | Más grandes que la RAM: se leen del SSD sin que el programa se cierre |
| 🔁 **Turnos en Rust** | Qué experto va a la gráfica y cuál a la CPU, en cada token (en C++ si no hay Rust) |

## 💬🤖 Dos modos

| Modo | Qué hace | Para |
|---|---|---|
| 💬 **chat** (por defecto) | Conversa contigo | Preguntar, escribir, pensar |
| 🤖 **agente** | **Controla tu equipo entero**: ve la pantalla, mueve el ratón, escribe, maneja ventanas, abre apps, usa la terminal y los archivos de cualquier carpeta. **No pide permiso para nada; solo te hace preguntas** | Programar y probar como lo haría una persona |

```bash
cece agente                      # 🤖 (lo mismo: cece chat --modo agente)
cece agente --carpeta ~/proyecto # donde trabaja
cece config modo agente          # siempre
```

| 🤖 Herramientas del agente | |
|---|---|
| 🖥️ `pantalla` | captura de la pantalla (el modelo la ve) + ventanas y ratón |
| 🖱️ `raton` | mover, clic, doble clic, clic derecho, arrastrar, rueda |
| ⌨️ `teclado` | escribir texto y atajos (`ctrl+s`, `alt+tab`, `cmd+space`…) |
| 🪟 `ventanas` · 🚀 `abrir` | ver y traer ventanas al frente · abrir apps, archivos y webs |
| 💻 `terminal` | cualquier orden, en cualquier carpeta (también en segundo plano) |
| 📄 `leer/escribir/editar_archivo` · `listar_archivos` · `buscar_en_archivos` | en todo el equipo |
| ⏳ `esperar` · ❓ `preguntar` | esperar a una app · preguntarte algo que le falte |

> [!WARNING]
> 🛑 **Para pararlo:** `Ctrl+C`, o lleva el ratón a la **esquina de arriba a la izquierda**. 📝 Todo lo que hace queda en
> `UserAndChats/agente/registro-FECHA.txt`.

**👁 Para que vea la pantalla:** un modelo con visión. Local: `cece instalar qwen3.5-9b` (o `gemma-4-12b`, `qwen3-vl-8b`,
`qwen4-35b-a3b`…) se baja **con su `mmproj`** y lo calcula ik_llama.cpp (o llama.cpp). Por API: OpenAI, Anthropic o
Google. Con visión, **tras cada clic, tecla o app que abre le llega una captura nueva** (en directo). Sin visión, recibe la
lista de ventanas con sus posiciones y trabaja con la terminal y el teclado.

### 👁 Que vea imágenes, archivos y tu pantalla

| En el chat | Qué hace |
|---|---|
| `/imagen foto.png ¿qué ves?` | la imagen va al modelo (PNG, JPG, GIF, BMP; WebP por API) |
| `/archivo informe.pdf` | texto, código, PDF (con `pdftotext`) o una carpeta entera (su lista), dentro del mensaje |
| `/pantalla ¿qué falla aquí?` | una captura de tu pantalla, ahora |
| `/directo` | cada mensaje lleva una captura nueva (lo que tengas delante, en directo) |
| arrastrar un archivo | se adjunta solo; luego escribes la pregunta |

En el panel: 📎 (o arrastrar, o pegar), 🖥 y «en directo». Por la API de OpenAI (`image_url` con `data:`), Anthropic
(`image` en base64) y Responses (`input_image`). Van al modelo las 4 imágenes más recientes y la última captura; si el
modelo no ve, le llega una nota.

| Sistema | Para el modo agente |
|---|---|
| 🪟 Windows | Nada: va de serie |
| 🍎 macOS | Dale a tu Terminal permiso de **Accesibilidad** y **Grabación de pantalla** (Ajustes del Sistema → Privacidad y seguridad) |
| 🐧 Linux X11 | `libXtst` (el instalador la pone si falta) |
| 🐧 Linux Wayland | `ydotool` (con `ydotoold` en marcha) y `grim`, `spectacle` o `gnome-screenshot`; sin ellos solo maneja las apps de X11, y el freno es `Ctrl+C` |

**🎯 Adivino de tokens:** la escritura especulativa propone lo que **más se ha usado en la tarea actual** (instrucciones,
archivos leídos, salidas de la terminal, respuestas…), no solo lo último: al reescribir un archivo que leyó al principio,
acierta **3,99 tokens por paso en vez de 1,73**.

## 💭 Niveles de razonamiento

| `no` | `bajo` | `medio` | `alto` ⭐ | `extra` | `max` | `xmax` | `personalizado` |
|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| 0 | 1.024 | 4.096 | 12.000 | 20.000 | 56.000 | sin límite + repasa | `--entrada N --salida N` |

`--pensar medio` al abrir, o `/pensar medio` en el chat. ⭐ = por defecto.

## ☁️ Modelos por API key

```bash
cece claves poner openai                       # te pide la clave sin que se vea
cece chat openai:gpt-5.5 --pensar alto
cece chat anthropic:claude-sonnet-5-5           # también google:… · kimi:… · deepseek:…
```

Las claves se guardan en `UserAndChats/claves.json`, solo legible por tu usuario. Nunca van en la línea de órdenes.

## 📊 Velocidad medida

Máquina de pruebas: **2 núcleos, sin gráfica, RAM de 26 GB/s**. En tu equipo: `cece bench`.

**Leer** un prompt de 512 tokens (MoE de 1 GB, Q4_K_M):

| | tok/s | |
|---|--:|---|
| ⚡ **ik_llama.cpp** (lo normal) | **~890** | `████████████████████` |
| 🧠 motor propio | 441 | `██████████` |
| 🦙 llama.cpp b12931 | 292 | `███████` |

**Escribir:**

| Modelo | tok/s |
|---|--:|
| MoE de 1 GB, **3 conversaciones a la vez** (lote continuo; de una en una: ~61) | ~111 en total |
| MoE de 1 GB, **8 a la vez** con su prompt cada una (`bench --a-la-vez`) | ~102 en total |
| MoE de 1 GB, todo en la RAM | 64–92 |
| Híbrido Qwen3.5 MoE con especulativa, texto que se repite (sin ella: ~155) | ~285 |
| mini-Kimi de 8,8 GB, **más grande que la RAM** (llama.cpp: 7,0) | ~8,6 |

> [!NOTE]
> Aquí manda la RAM: cada token lee cientos de MB. Con una gráfica, más núcleos o RAM más rápida, sube.

## ⌨️ Órdenes

**En la terminal** (`cece ayuda` las enseña todas):

| Orden | Qué hace |
|---|---|
| `servir [modelo] [--paralelo N] [--cola N] [--abrir]` | 🌐 panel web y API local (`/metrics` para Prometheus) |
| `integrar claude-code\|codex\|opencode\|vscode` | conectar esas herramientas (`--escribir` lo guarda) |
| `chat [modelo]` · `chat --continuar 1` | conversar · seguir el último chat |
| `instalar <modelo>` | del catálogo, `hf:usuario/repo:CUANT` o un `.gguf` tuyo |
| `modelos` · `chats` | lo instalado · lo guardado |
| `bench [modelo]` · `bench --a-la-vez 1,2,4,8` | medir los tok/s · con varias conversaciones a la vez |
| `comprimir <modelo> Q4_K_M` | pasarlo a menos bits (el original se queda) |
| `equipo` · `graficas` | qué ve y qué usa · controladores |
| `config [clave valor]` | ajustes por defecto |
| `plugins` · `claves` | herramientas de la IA · API keys |
| `actualizar programa` | ponerlo todo al día |

**Dentro del chat:**

| Orden | Qué hace |
|---|---|
| `/nuevo` · `/chats` · `/abrir N` · `/borrar N` | chats |
| `/pensar NIVEL` | razonamiento |
| `/compactar` | resumir ya lo antiguo |
| `/recordar` · `/memoria` · `/olvidar` | memoria |
| `/sistema TEXTO` · `/temp 0.7` | instrucciones · temperatura |
| `/plugins` · `/plan` · `/cocina` | herramientas · reparto · expertos |
| `/imagen` · `/archivo` · `/pantalla` · `/directo` | 👁 enseñarle imágenes, archivos, PDF y tu pantalla |
| `/salir` · **Ctrl+C** | guardar y salir · cortar la respuesta |

## 🖥️ Funciona con cualquier gráfica

| Gráfica | Usa |
|---|---|
| NVIDIA RTX 20 a 50 | CUDA o Vulkan |
| AMD Radeon RX 5000 a 9000 e integradas | Vulkan (ROCm opcional) |
| Intel Arc e Iris Xe | Vulkan (SYCL opcional) |
| Apple M1 a M4 | Metal |
| Sin gráfica | CPU (elige sola SSE4.2, AVX2, AVX-512…) |

Varias gráficas, incluso de marcas distintas, se reparten el modelo. `cece equipo` dice qué ve.

## 🧰 Más herramientas

- 🧮 **Calculadora de tok/s:** [en la web](https://cece131015-ctrl.github.io/cece-local-ai-run/) ·
  [sin internet](herramientas/calculadora-tokens.html)
- 🔌 **Creador de plugins:** [en la web](https://cece131015-ctrl.github.io/cece-local-ai-run/plugins.html) ·
  [sin internet](herramientas/creador-plugins.html) · [formato](docs/PLUGINS.md)

## 📁 Dónde se guarda

| Sistema | Carpeta |
|---|---|
| Windows | `%LOCALAPPDATA%\cece-local-ai` |
| macOS | `~/Library/Application Support/cece-local-ai` |
| Linux | `~/.local/share/cece-local-ai` |

Dentro: `Modelos/` (los GGUF; los que dejes ahí también valen) y `UserAndChats/` (chats, memoria, contexto, claves y
ajustes). Se cambia con `CECE_HOME`, `CECE_MODELOS` y `CECE_USUARIO`.

## 🗂️ El código

```text
src/          el programa: órdenes, chat, motores, compactación, plugins
src/servidor.hpp · api_ia.hpp · agentes.hpp · rag.hpp   🌐 servir: API, agentes, documentos
src/equipo.hpp · agente_equipo.hpp   🤖 modo agente: pantalla, ratón, teclado, ventanas, apps, terminal
panel/        🖥️ el panel web (va dentro del programa)
nucleo/       🧠 el motor propio: modelos, CPU, gráfica, cocina, adivino
nucleo/rust/  🔁 turnos de la gráfica y la RAM
lector-ik/    ⚡ lectura con ik_llama.cpp
plugins/      🔌 plugins de serie
web/          🧮 calculadora y creador de plugins
pruebas/      ✅ las pruebas de los tres sistemas
```

## ✅ Pruebas

Cada cambio se prueba solo en Windows (280 pruebas), Linux (261) y macOS (256): instalar, chatear con los dos motores,
el motor propio contra llama.cpp, la lectura con ik_llama.cpp, el mismo texto con y sin especulativa, el agente (captura
de pantalla y ratón de verdad en los tres), la visión, plugins, compactación y más.

```bash
python pruebas/probar.py --modelos <carpeta con los GGUF de prueba>
```

## 🙏 Créditos

[llama.cpp](https://github.com/ggml-org/llama.cpp) (respaldo, b12931) ·
[ik_llama.cpp](https://github.com/ikawrakow/ik_llama.cpp) (lectura) ·
[Hermes Agent](https://github.com/NousResearch/hermes-agent) (compactación) · [cpp-httplib](https://github.com/yhirose/cpp-httplib) (servidor) · ggml y llamafile (núcleos) · todos MIT.
Lo copiado y sus licencias: [nucleo/AVISOS.md](nucleo/AVISOS.md).

---

<div align="center">

📜 [Historial de cambios](docs/CAMBIOS.md) · 🌐 [Servidor](docs/SERVIDOR.md) · 📖 [Detalles](docs/DETALLES.md) · 🔌 [Plugins](docs/PLUGINS.md) ·
⚖️ [Licencia MIT](LICENSE)

</div>
