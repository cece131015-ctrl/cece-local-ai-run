# 🌐 `cece servir`: el entorno de IA local

Volver al [README](../README.md).

```bash
cece servir                       # el modelo por defecto, en http://127.0.0.1:8080
cece servir qwen3.6-35b-a3b --paralelo 4 --abrir
cece servir --host 0.0.0.0 --clave MI-CLAVE     # para otros equipos de tu red (pide clave)
```

| Opción | Qué hace | Ajuste (`cece config …`) |
|---|---|---|
| `--puerto N` | puerto (8080) | `servir-puerto` |
| `--host IP` | dirección; fuera de `127.0.0.1` exige `--clave` | `servir-host` |
| `--clave X` | los clientes mandan `Authorization: Bearer X` o `x-api-key: X` (también `CECE_API_KEY`) | `servir-clave` |
| `--paralelo N` | 🚦 conversaciones a la vez con el motor propio (lote continuo) | `servir-paralelo` |
| `--modelos-a-la-vez N` | modelos locales cargados a la vez (1) | `servir-modelos` |
| `--ram-contextos GB` | RAM para la caché de contexto de las conversaciones (un tercio de la libre) | |
| `--abrir` | abre el panel en el navegador | |

Además valen las opciones de siempre del motor (`--motor`, `--vram`, `--ram-expertos`, `--contexto`…).

## API

| Ruta | Compatible con | Notas |
|---|---|---|
| `GET /v1/models` | OpenAI / Anthropic | los instalados, `auto`, los de API key con clave y `agente:…` |
| `POST /v1/chat/completions` | OpenAI Chat Completions | `stream`, `tools`, `tool_choice`, `reasoning_effort`, `stop`, `max_tokens`, `temperature`, `top_p`, `stream_options.include_usage` |
| `POST /v1/responses` | OpenAI Responses (Codex) | `instructions`, `input`, herramientas `function` y `custom`, `reasoning.effort`, `stream` |
| `POST /v1/messages` | Anthropic Messages (Claude Code) | `system`, bloques `text`/`tool_use`/`tool_result`, `tools`, `thinking`, `stop_sequences`, `stream` |
| `POST /v1/messages/count_tokens` | Anthropic | |
| `GET /health` | | estado (`ok` o `stopping`), modelos cargados, peticiones en marcha y capacidad |
| `GET /metrics` | Prometheus | peticiones, rechazadas, tokens, lote, adivino, contextos en RAM, CPU, RAM y VRAM |

**Qué modelo responde.** El nombre que mande el cliente: un modelo instalado, `proveedor:modelo` (por API key), `agente:NOMBRE`
(sus instrucciones y su modelo) o `auto` (lo elige el router). Un nombre que no existe (p. ej. `claude-sonnet-…` de Claude Code
o `gpt-5` de Codex) usa el modelo por defecto, así esas herramientas funcionan sin tocar su lista de modelos.

**Herramientas.** Los modelos locales no comparten una forma de llamar funciones, así que se describen en las instrucciones con
el formato de Hermes/Qwen (`<tool_call>{"name": …, "arguments": …}</tool_call>`), el que más modelos abiertos conocen, y la
respuesta se traduce a `tool_calls` (OpenAI), `tool_use` (Anthropic) o `function_call` (Responses). Lo que vuelve del cliente
(`tool`, `tool_result`, `function_call_output`) llega al modelo como `<tool_response>`. Cuánto acierta llamando herramientas
depende del modelo: los entrenados para ello (Qwen3, Qwen3-Coder, gpt-oss, DeepSeek, Kimi…) lo hacen bien.

**⏹ Parar.** `POST /api/apagar` (solo con el token del panel, cabecera `X-Cece-Token`) para el servidor de forma
ordenada, como Ctrl+C: guarda el contexto en el disco. Lo usa la app de Windows al cerrarla; ella arranca el servidor con
su propio token (`CECE_PANEL_TOKEN`).

**👁 Imágenes.** En `/v1/chat/completions` (`{"type":"image_url","image_url":{"url":"data:image/png;base64,…"}}`),
`/v1/messages` (`{"type":"image","source":{"type":"base64",…}}`, también dentro de `tool_result`, y documentos de texto) y
`/v1/responses` (`input_image`). Se guardan en `UserAndChats/adjuntos` y le llegan al modelo como imagen si la ve (local con su
`mmproj`, o por API); si no, una nota. Las URL `http(s)` no se descargan (el servidor no sale a internet solo): mándalas en
base64. El panel manda imágenes, archivos (texto, código, PDF) y capturas de la pantalla del equipo (`pantalla: true`).

**Razonamiento.** `reasoning_effort` / `reasoning.effort` / `thinking.budget_tokens` se convierten en los niveles de siempre
(`none` → no, `low` → bajo, `medium` → medio, `high` → alto, `xhigh` → extra). Sin decir nada: el nivel `pensar` de `config`, o
`medio`. El razonamiento sale como `reasoning_content` (OpenAI), bloques `thinking` (Anthropic, si los pidió) o `reasoning`.

## Conectar herramientas

```bash
cece integrar                    # la lista
cece integrar codex              # enseña qué poner
cece integrar codex --escribir   # lo añade a ~/.codex/config.toml (guarda una copia del que había)
```

| Herramienta | Archivo | API que usa |
|---|---|---|
| Claude Code (terminal y VS Code) | `~/.claude/settings.json` (`env`) | Anthropic |
| Codex | `~/.codex/config.toml` (`model_providers.cece`, `wire_api = "responses"`) | Responses |
| OpenCode | `~/.config/opencode/opencode.json` (`@ai-sdk/openai-compatible`) | Chat Completions |
| VS Code con Continue | `~/.continue/config.yaml` | Chat Completions |
| Cline, Roo Code y otras | proveedor «OpenAI compatible» con `http://127.0.0.1:8080/v1` | Chat Completions |

## Motor

- **⚡ Qué motor.** El propio (con ik_llama.cpp leyendo el prompt) si sabe ejecutar el modelo. Los modelos con tabla Engram
  (Qwen4, DeepSeek V4.1) y lo que el propio no sabe, **Magnitude** si sabe esa arquitectura (`cece-magnitude`, un proceso
  aparte en `127.0.0.1`; registro en `registros/magnitude.log`; sus núcleos afinados, en `magnitude/`). Lo demás, o si
  Magnitude no puede, **ik_llama.cpp entero** (`cece-ik-servidor`, igual; registro en `registros/ik-servidor.log`);
  llama.cpp de respaldo. `--motor magnitude|ik|cece|llama` para elegirlo.
- **📖 Diccionario Engram.** Lo último que escribe cada cliente y lo que responde el modelo, los resultados de las
  herramientas de los agentes y los documentos se aprenden en `engram/`, y cualquier modelo lo usa de borrador (ver el
  README). `cece config engram no` lo apaga.

- **🧠 Caché de contexto por conversación.** Cada conversación (sus instrucciones y su primer mensaje la identifican) deja su
  memoria K/V en la RAM cuando se atiende a otra; al volver, se recupera y solo se lee lo nuevo. Las más antiguas salen
  cuando falta sitio.
- **🚦 Lote continuo (`--paralelo N`, motor propio).** Hasta N conversaciones a la vez, cada una en su hueco (con su memoria
  K/V y lo que ya leyó). Quien llega lee su prompt aparte, por trozos grandes, entre paso y paso; y cada paso de escritura
  calcula un token de todas las que escriben juntas: proyecciones, expertos y salida se leen una vez para todas, y la atención
  va por conversación. Da los mismos tokens que de una en una (`nucleo-prueba modelo.gguf --lote-igual`). Sin escritura
  especulativa (eso es para una sola conversación); con `--paralelo 1` (lo normal) cada petición usa el camino completo.
  - Medido aquí (2 núcleos, MoE de 1 GB Q4_K_M): 3 a la vez dan ~111 tok/s en total, frente a ~61 de una en una.
  - Cada conversación tiene el contexto del modelo, o menos si no caben todas en un tercio de la RAM libre (lo avisa).
  - La memoria K/V de cada hueco crece según la usa (no se reserva entera al empezar).
  - **Prefijo compartido:** quien llega con un prompt que empieza como el de otro hueco (mismas instrucciones, mismo
    documento) copia esa parte de su memoria K/V y solo lee lo demás. No con capas recurrentes.
  - Mientras otras escriben, el trozo de prompt que se lee entre paso y paso se ajusta a lo que tarda un paso (32–512 tokens).
  - Medir en tu equipo: `cece bench modelo --a-la-vez 1,2,4,8` (se apunta en `rendimiento.json`).
- **🚥 Fiabilidad.**
  - Con más de `--cola N` peticiones con un modelo (32 de serie, ajuste `servir-cola`) contesta `503` con `Retry-After`.
  - Si el cliente se va, se corta lo suyo (también mientras se lee su prompt en el lote).
  - Ctrl+C o SIGTERM: parada ordenada (no acepta más, corta lo que va, descarga los modelos y sale con 0). Otra vez: ya.
- **🔮 Adivino y expertos.** Los expertos se traen antes de pedirlos y lo mal adivinado que aún no se leyó no se lee. El panel
  enseña lo que acierta y lo que cubre, cuántos vinieron del SSD y cuánto se esperó.
- **📊 Perfil de rendimiento.** Lo que mide cada modelo en este equipo (escribe y lee) se guarda en `UserAndChats/rendimiento.json`
  junto a la huella del equipo; lo enseña el panel. El equipo (RAM, ancho de banda, enlace RAM→GPU) se mide al arrancar la
  primera vez (`equipo.json`).

## Agentes

`UserAndChats/agentes.json` (también desde el panel):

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

| Herramienta | Qué hace | Permiso |
|---|---|---|
| `ejecutar_codigo` | Python, JavaScript, Bash o PowerShell, 60 s como mucho | 🔐 |
| `leer_archivo` · `listar_archivos` · `buscar_en_archivos` | en la carpeta de trabajo | |
| `escribir_archivo` | en la carpeta de trabajo | 🔐 |
| `buscar_documentos` | RAG en tus documentos | |
| `recordar` | memoria a largo plazo | |
| `delegar` | pasa una parte a otro agente (multiagente) | |
| `plugins` | todos tus plugins | 🔐 |

| `equipo` | 🤖 controla el equipo entero: pantalla (también en texto), ratón, teclado, acciones encadenadas, ventanas, apps, navegador por dentro, cámara, terminal, archivos y carpetas en cualquier sitio, y crear imágenes, audio, vídeos y PDF | — |

**🤖 El agente `operador`** (de serie, con `equipo`) es el modo agente en el panel: no pide permiso para nada y solo puede
preguntarte algo (sale en el chat con una caja para contestar). Sus capturas se ven en el chat. Para pararlo: el ratón a la
esquina de arriba a la izquierda. Un modelo local con su `mmproj-….gguf` al lado se carga con llama.cpp para que vea.

🔐 = el panel pregunta antes («Sí», «Sí a todas» o «No»), salvo que el agente tenga `"aprobar": "auto"`. Las herramientas de
archivos no salen de la carpeta de trabajo (`espacio`, por defecto `UserAndChats/espacio`). Ejecutar código **no** está aislado
del resto del equipo: corre como tu usuario.

**Router (`auto`).** Primero tus reglas; si no hay y tienes varios modelos instalados, por el tipo de tarea: código → un
modelo con «coder/code» en el nombre; razonar → uno con «think/r1» o el más grande; mensajes cortos → el más pequeño.

## Documentos (RAG)

Desde el panel: una carpeta o un archivo de este equipo, o un texto pegado. Se parten en trozos de ~900 letras y se buscan con
BM25 (palabras de la pregunta, pesadas por lo raras que son), sin internet ni modelo de embeddings. Lee texto, Markdown,
código, CSV/JSON/YAML, HTML y PDF (con `pdftotext`). Se usan en el chat con «📚 documentos», o con la herramienta
`buscar_documentos` de los agentes. Índice: `UserAndChats/documentos/indice.json`.

## Seguridad

- Escucha solo en `127.0.0.1` salvo que digas otra dirección, y entonces exige clave.
- La API del panel (`/api/…`) solo acepta peticiones con el token que el panel recibe al cargarse: una web que visites no lo
  puede leer, así que no puede usar el servidor desde tu navegador. Además se comprueba la cabecera `Host` (contra el
  «DNS rebinding») y los POST tienen que ser JSON.
- Las descargas lanzan `cece instalar` con nombres comprobados (letras, números y `.-_:/+@`).

## No probado aquí

Con Claude Code, Codex, OpenCode o VS Code de verdad (aquí no están): se probaron sus formatos de API de punta a punta con
peticiones como las suyas y un modelo falso que llama herramientas. Tampoco con una gráfica real ni en Windows/macOS más allá
de las pruebas automáticas.

Magnitude con un modelo de verdad: aquí se compiló y se comprobó su arranque, pero la conexión se prueba en las pruebas
automáticas con uno falso (`pruebas/magnitude_falso.py`) que contesta como él, porque desde aquí no se pueden bajar
modelos reales.

ik_llama.cpp entero con un modelo de verdad y con CUDA: aquí solo con la CPU y un modelo de prueba con pesos al azar
(arranca, lee, escribe y respeta `max_tokens`); la visión con ik_llama.cpp no se pudo probar (los modelos de prueba usan un
tokenizador que ik_llama.cpp no conoce, y desde aquí no se pueden bajar modelos reales).

## 📱 El móvil (puerto 8090, en la red de casa)

Un segundo servidor, solo para móviles vinculados (ver el README: **📱 Cece en el móvil**). Sin la cookie `cece_movil`
(o la cabecera `X-Cece-Movil`) de un móvil vinculado solo responde a `/movil` (la página), su icono y
`POST /movil/vincular {"codigo", "nombre"}`.

| Ruta | Qué |
|---|---|
| `GET /api/estado`, `/api/modelos`, `/api/descargas`, `/api/chats`… · `POST /api/chat`, `/api/descargas`, `/api/modelos/defecto`, `/api/respuesta`, `/api/permiso` | las del panel, pasadas a `127.0.0.1` con su token |
| `GET /api/movil/yo` · `POST /api/movil/salir` | quién soy · desvincular este móvil |
| `GET /api/movil/apps` · `POST /api/movil/abrir {"abrir"}` | apps del PC · abrir una de la lista (o una web) |
| `POST /api/movil/consola {"orden", "shell": "powershell" o "cmd"}` | una orden (`cd` cambia la carpeta de ese móvil) |
| `GET /api/movil/biblioteca?ruta=` · `GET /movil/archivo?ruta=` (con Range) | listar · ver u oír |
| `POST /api/movil/biblioteca/subir?ruta=` (multipart) · `/carpeta` · `/borrar` | subir · crear carpeta · a la papelera |
| `GET /api/movil/info?ruta=` · `GET /movil/ver?ruta=&t=` · `GET /movil/subtitulos?ruta=[&pista=]&t=` | duración y subtítulos · convertido al vuelo (MP4 por trozos) desde el segundo `t` · subtítulos en WebVTT |

En el panel del PC: `GET /api/movil` (dirección, código, QR, móviles, red y firewall), `POST /api/movil/codigo` (otro
código), `POST /api/movil/quitar {"id"}` y `POST /api/movil/firewall` (Windows: pone la regla; pide administrador).
