# 📖 Detalles

Instalación a fondo, equipos, catálogo, carpetas y pruebas. Volver al [README](../README.md).

## ⚡ Instalar en Windows con una línea

En PowerShell:

```powershell
irm https://raw.githubusercontent.com/cece131015-ctrl/cece-local-ai-run/main/instalar-web.ps1 | iex
```

Descarga el código, instala solo lo que falte sin preguntar (Git, Visual Studio Build Tools con C++, CMake y el Vulkan SDK; piden permiso de administrador), lo compila y lo deja en `%LOCALAPPDATA%\cece-local-ai\bin`, con el alias corto `cece`. **Volver a lanzar la misma línea lo pone todo al día**: el código de cece-local-ai-run y esas herramientas (con winget, si las instaló winget); lo mismo hace `cece-local-ai-run actualizar programa`. Para no actualizar las herramientas: `$env:CECE_SIN_ACTUALIZAR = "1"`. En Linux y macOS: `curl -fsSL https://raw.githubusercontent.com/cece131015-ctrl/cece-local-ai-run/main/instalar-web.sh | bash` (también actualiza al relanzarlo). Antes de lanzarlo puedes poner `$env:CECE_BACKENDS = "vulkan"` (o `cuda,vulkan`) y `$env:CECE_NATIVO = "1"`. Tarda varios minutos porque compila. **Smart App Control:** si Windows tiene activado el «Control inteligente de aplicaciones», bloquea todo programa compilado en el PC (la compilación falla con `MSB8066 … código 4551`); el instalador lo detecta al empezar y explica cómo desactivarlo (no lo cambia por ti). Si falla la compilación guarda el registro en `%LOCALAPPDATA%\cece-local-ai\compilacion.log`, reintenta una vez y, si es la parte de Vulkan, termina la instalación sin ella (solo CPU); un antivirus que bloquee programas recién compilados suele ser la causa (excluye `%LOCALAPPDATA%\cece-local-ai`). Léelo antes si quieres: es `instalar-web.ps1`.

## Funciona con cualquier equipo

Un solo programa sirve para cualquier procesador y cualquier gráfica. Cada backend de GPU y cada variante de CPU es una
biblioteca aparte, y al arrancar se cargan las que tu equipo puede usar.

| Gráfica | Backend que usa | Alternativa |
| --- | --- | --- |
| NVIDIA GeForce RTX 50, 40, 30 y 20 (y GTX 16) | CUDA (para las RTX 50 hace falta CUDA 12.8 o más nuevo) | Vulkan |
| AMD Radeon RX 9000, 7000, 6000 y 5000, AI PRO R9700 | Vulkan, o ROCm si está compilado | ROCm/HIP |
| AMD integradas: Radeon 8060S/8050S (Strix Halo), 890M, 780M… | Vulkan, con memoria unificada | ROCm/HIP |
| Intel Arc B (B580, B570, Pro B50/B60), Arc A, Arc 140V, Iris Xe | Vulkan, o SYCL si está compilado | SYCL (oneAPI) |
| Apple M1 a M4 | Metal | — |
| Sin gráfica | CPU: elige sola la variante (SSE4.2, AVX2, AVX-512, Zen 4, ARM…) | — |

- **Una tarjeta que ven dos backends** (una RTX por CUDA y por Vulkan) se usa una sola vez, con el mejor de los dos.
- **Varias gráficas, aunque sean de marcas distintas,** se reparten el modelo. Si hay una dedicada, la integrada no se
  usa, salvo que la pidas con `--gpu`.
- **La RAM puede ser de cualquier tamaño.** El motor mide su velocidad y la de la conexión RAM→GPU (la primera vez, y
  se guarda en `equipo.json`), y con eso decide cuánto calcula la CPU y cuánto se sube a la gráfica. Si el modelo no
  cabe, se lee desde el SSD.
- `cece-local-ai-run equipo` enseña qué ve y qué usa. Para elegir a mano: `--backend vulkan` (o `cuda`, `rocm`,
  `sycl`, `metal`, `cpu`), `--gpu 0,1` o `--cpu`. Para volver a medir: `equipo --medir`.

## Instalar

| Sistema | Orden | Necesita |
| --- | --- | --- |
| **Windows** | `instalar.bat` (o `.\instalar.ps1`) | Nada que instalar a mano: el instalador pone Git, Visual Studio 2022 Build Tools (C++), CMake y el Vulkan SDK si faltan (piden permiso de administrador). Con una NVIDIA, el **CUDA Toolkit** es opcional (más rápido que Vulkan) |
| **Linux** | `./instalar.sh` | Nada que instalar a mano: pone con apt, dnf, pacman, zypper o apk el compilador, `git` y `curl`, y los paquetes de Vulkan (pide `sudo`); CMake 3.18+ se descarga solo si falta |
| **macOS** | `./instalar.sh` | Si faltan las Xcode Command Line Tools, el script abre su instalador y espera (CMake se descarga solo si falta). Usa Metal |

El script ve qué gráficas y herramientas hay y compila los backends que correspondan. La primera vez descarga y compila
llama.cpp, y tarda bastante. Otras opciones:

- `.\instalar.ps1 -Backends cuda,vulkan` o `./instalar.sh cuda,vulkan` para elegir los backends;
- `hip` (ROCm para Radeon) y `sycl` (oneAPI para Intel Arc), que son **experimentales**;
- `-Nativo` / `--nativo` para compilar solo para tu equipo (más rápido de compilar, pero no sirve en otros).

En Windows la carpeta instalada lleva también las bibliotecas de CUDA, así que la puedes copiar a otro PC.

## 🧮 Calculadora de tokens por segundo

En la web: https://cece131015-ctrl.github.io/cece-local-ai-run/ (se publica sola desde `web/index.html` una vez activado GitHub Pages: Settings → Pages → Source «GitHub Actions»; `herramientas/calculadora-tokens.html` es la misma, para abrirla sin internet): eliges placa, CPU, gráfica, RAM, SSD y modelo y estima los tok/s al escribir y leer. Es una estimación, no una medida.

## 🎯 Perfiles de equipo (2.5)

```
cece-local-ai-run perfil            # lista los perfiles
cece-local-ai-run perfil 16-32      # tabla por cuantización
cece-local-ai-run chat --equipo 16-32   # limita VRAM/RAM al perfil y usa su modelo y cuantización
```

| Perfil | Equipo | Modelo | Objetivo | Estimado (cuantización) |
|---|---|---|---|---|
| `16-32` | 16 GB VRAM (~900 GB/s) + 32 GB RAM | gpt-oss 120B | leer 300 (llama.cpp: 210-231) · escribir 50 tok/s | ≈ 60 escribir con **Q2_K (~3 bits, 44 GB)**; leer ≈ 1000 en teoría (lotes de 2048 por el puente PCIe) |
| `5090-128` | RTX 5090 32 GB + 128 GB RAM | Kimi K2.7 Code | — | ≈ 13 leer / 4 escribir con IQ1_M; Q2 ≈ 1,4 escribir (limita el SSD) |

Leer no es el problema: con lotes grandes los expertos viajan por PCIe y se calculan en la gráfica (lo que hace llama.cpp); el límite está en escribir, que depende del ancho de banda de la memoria. Honesto: con el formato original de gpt-oss (MXFP4, 62 GB) el perfil 16-32 da ~12 tok/s; el objetivo solo se alcanza recuantizando a ~3 bits (pierde calidad). Kimi K2.7 Code (1 T de parámetros) no cabe en 160 GB: lo que sobra se lee del SSD. Son estimaciones (±30 %), no mediciones en hardware real. gpt-oss corre por llama.cpp (no es una de las arquitecturas del motor propio).

## 📁 Carpetas de modelos y de usuario

Dentro de la carpeta de datos (`%LOCALAPPDATA%\cece-local-ai` en Windows) hay dos sitios, que crea el instalador:

- **`Modelos`** (`C:\Users\<tú>\AppData\Local\cece-local-ai\Modelos`): ahí se guardan **todos los modelos** y desde ahí arrancan. Lo que descargas con `instalar` va ahí, y cualquier `.gguf` que dejes tú dentro aparece en `modelos` y se usa por su nombre (`chat <nombre>`). Con `CECE_MODELOS=otra/carpeta` eliges otra (por ejemplo un disco grande).
- **`UserAndChats`** (`…\cece-local-ai\UserAndChats`): los **recuerdos y datos del usuario**: los chats, la memoria a largo plazo (`/recordar`), el contexto guardado de cada chat y tus ajustes (modelo por defecto). Con `CECE_USUARIO=otra/carpeta` eliges otra.

Si vienes de una versión anterior, la primera vez que lo ejecutas se mueve todo a su sitio (la carpeta `modelos` pasa a `Modelos`, y `chats`, `memoria.json`, `contexto` y `config.json` a `UserAndChats`). En el repositorio, `modelos/` solo explica esto: los `.gguf` no se suben.

## 🔌 Motor externo (2.6)

Orden de motores: **externo → motor propio → llama.cpp (solo de respaldo)**. El motor externo corre Qwen3.5/3.6/3.8, Hy4-Flash e Inkling; el resto (gpt-oss, Kimi K2.x…) sigue por el motor propio o llama.cpp, porque el motor externo no los tiene.

```
export CECE_EXTERNO_DIR=~/motor-externo                  # la carpeta del motor externo, ya preparada con su ./setup.sh
export CECE_EXTERNO_CONFIG=~/motor-externo/<modelo>.json
cece-local-ai-run chat <modelo> --motor externo   # o --externo-dir / --externo-config
```

Arranca el servidor del motor externo (su `server.py`) y le habla por la API OpenAI con curl. **No probado con un motor externo real** (aquí no hay GPU ni el motor externo compilado): lo comprobado es la elección de motor y el respaldo cuando el motor externo no está. No se ha borrado llama.cpp: quitarlo dejaría sin funcionar gpt-oss 120B y Kimi K2.7 Code.

## 📚 Todos los DeepSeek, Qwen y Kimi

`cece-local-ai-run actualizar --todos` pregunta a Hugging Face por todos los GGUF de DeepSeek, Qwen y Kimi de cuantizadores de confianza (unsloth, bartowski, ggml-org, lmstudio-community, ISTA-DASLab y los oficiales), añade al catálogo uno por modelo y comprueba sus cuantizaciones. Hace falta internet; la lista cambia sola cuando salen modelos nuevos. El catálogo de serie ya trae los más importantes.

## Modelos del catálogo

| id | Modelo | En tu PC (RTX 5060 8 GB + 16 GB) |
| --- | --- | --- |
| `qwen3.6-35b-a3b` | MoE 35B, 3B activos | El más rápido de la lista |
| `qwen3.8-27b` | Denso 27B | Cabe a ~3 bits, repartido entre GPU y RAM: va, pero despacio |
| `qwen3.8-flash-next` | MoE 125B (6B activos) + tabla de 51B | Los expertos en RAM y SSD: funciona, aunque lento |
| `deepseek-v4.1-flash` | MoE 552B + Engram 196B | El GGUF más pequeño ronda 250 GB: casi todo sale del SSD, muy lento |
| `kimi-k3.1-pro`, `kimi-k3` | MoE de clase 3T | Más de 300 GB: técnicamente arranca desde el SSD, en la práctica no es usable |

`instalar` elige **la cuantización más grande que cabe en VRAM + RAM**. Si no cabe ninguna, elige la más pequeña y te
avisa de que se leerá del SSD. Con `--cuant` eliges tú.

### Cualquier modelo: el catálogo se actualiza solo

Si escribes un nombre que no está en el catálogo, `instalar`:

1. busca repos GGUF en Hugging Face, primando los que contienen el nombre y los de cuantizadores conocidos (unsloth,
   bartowski…);
2. lo añade al catálogo (`catalogo.json`) con alternativas por si falla;
3. agrupa los archivos por cuantización (también los partidos en `-00001-of-0000N`) y descarga la que cabe;
4. **lee el GGUF**: arquitectura, parámetros, expertos, contexto, si trae plantilla de chat y tablas que pueden quedarse
   en el SSD. Comprueba si llama.cpp sabe ejecutarlo y te enseña cómo lo repartiría.

Si un repo deja de existir, el motor prueba las alternativas y la búsqueda, y guarda la fuente que funciona.
`CECE_CATALOGO_URL` puede apuntar a un catálogo tuyo en JSON (por ejemplo, en GitHub), y `actualizar` lo mezcla.

## Cómo reparte la memoria

Las cifras no se adivinan: el motor **mide** cada plan con llama.cpp sin reservar memoria.

- **MoE:** el tronco va a la GPU y todos los expertos a la RAM. La VRAM que sobra se convierte en una caché de expertos
  (`moe_cache`) que se va llenando con los más usados, como nivel de VRAM. Los expertos que no están
  en la caché se reparten entre la CPU y la GPU según quién los mueva más rápido: la RAM o la conexión RAM→GPU, las
  dos medidas en tu equipo.
- **Gráficas integradas y Macs:** como la VRAM es la misma RAM, no se duplica nada en una caché; el modelo va entero a
  la gráfica si cabe.
- **Si el tronco no cabe** (o el modelo es denso), usa el ajuste automático de llama.cpp, que reparte capas y expertos.
- **Modelos más grandes que la RAM:** se mapean desde el SSD y el sistema trae lo que se usa. Las tablas n-grama y
  Engram (Qwen3.8-Flash-Next, DeepSeek V4.1) se leen por filas (`lazy`).
- **Memoria de la conversación (KV) en 8 bits con GPU** (16 bits si todo va en la CPU y sobra RAM). Si el modelo no
  admite 8 bits, vuelve solo a 16.
- **Contexto de 8K por defecto** (`--contexto`). Cuando se llena, olvida los mensajes más antiguos y te lo dice.
- **Plantilla de chat del propio modelo** (Jinja de llama.cpp). El razonamiento (`<think>`) se muestra en gris y se
  guarda aparte.

## Dónde se guarda todo

`%LOCALAPPDATA%\cece-local-ai` (Windows), `~/Library/Application Support/cece-local-ai` (Mac) o
`~/.local/share/cece-local-ai` (Linux). Lo puedes cambiar con `CECE_HOME`; los modelos con `CECE_MODELOS` y lo del usuario con `CECE_USUARIO`.

```
Modelos/<id>/<cuant>/…                      los GGUF descargados (y los que pongas a mano)
UserAndChats/chats/AAAAMMDD-HHMMSS-titulo.json   un archivo por conversación (mensajes, razonamiento, tok/s, fecha)
UserAndChats/contexto/*.kv                  lo que el modelo ya leyó de cada chat (los 4 últimos)
UserAndChats/memoria.json                   la memoria a largo plazo (/recordar)
UserAndChats/config.json                    el modelo por defecto
catalogo.json                               el catálogo, con lo que va descubriendo
plugins/                                    los plugins de las IAs (los de serie se instalan solos)
```

Para modelos privados o con licencia aceptada en Hugging Face: `HF_TOKEN=…`.

## Archivos

```
src/cece-local-ai-run.cpp   órdenes, instalación y chat
src/motor.hpp               carga, plantilla de chat, KV reutilizado entre turnos, razonamiento, Ctrl+C
src/plan.hpp                el reparto cocinero/ayudante/pasaplatos/despensa
src/gguf_info.hpp           lee el GGUF y entiende qué necesita
src/catalogo.hpp            catálogo, búsqueda en Hugging Face, elección de cuantización y descargas (curl)
src/chats.hpp               guardar, listar, abrir y borrar chats
src/memoria.hpp             memoria a largo plazo (/recordar, /memoria, /olvidar)
src/plugins.hpp             plugins en cualquier lenguaje: cadenas de pasos, de serie, crear y probar
plugins/                    los plugins de serie (van dentro del programa) · plantillas/: las de «plugins nuevo» y la web
src/hardware.hpp            gráficas de todas las marcas (fichas, deduplicado, mejor backend), CPU, RAM y medidas
src/util.hpp                consola, procesos y rutas para los tres sistemas
src/motor_cece.hpp          el motor propio con la misma forma que el de llama.cpp (chat y banco)
src/controladores.hpp       gráficas del sistema, Vulkan y controladores recomendados para IA
src/compactar.hpp           compactación de la conversación al llenarse el contexto (método de Hermes Agent, MIT)
src/lector_llama.hpp        motor mixto: llama.cpp lee el prompt y el motor propio escribe
src/lector_ik.hpp           lector ik_llama.cpp: ik_llama.cpp lee el prompt y el motor propio escribe
src/motor_remoto.hpp        modelos por API key: OpenAI, Anthropic, Google, Kimi y DeepSeek
src/motor_externo.hpp       motor externo (Qwen3.x y otros) por su servidor OpenAI
src/perfiles.hpp            perfiles de equipo (`perfil`, `--equipo`)
lector-ik/                  biblioteca cece_ik: compila un commit fijo de ik_llama.cpp aparte, sin chocar con llama.cpp
web/                        calculadora de tok/s y creador de plugins (GitHub Pages)

nucleo/                     🧠 el motor propio (biblioteca cece-nucleo)
  src/core/gguf.*           lector de GGUF (también partido en varios archivos)
  src/quant/                formatos de los pesos y descuantización (copiada de ggml, nombres propios)
  src/quant/ggml/repack_*   núcleos de 8 filas x 4 tokens de ggml (leer el prompt)
  src/quant/ggml/llamafile/ tinyBLAS de llamafile (leer el prompt con Q8_0/Q5_0/F16…)
  src/kernels/cpu/          productos con pesos cuantizados (AVX2 o genérico, se elige al arrancar), normas, RoPE/YaRN,
                            atención por grupos y softmax con AVX2 (simd_avx2.cpp)
  src/kernels/vulkan/       👨‍🍳 el cocinero: shaders (matvec.comp y matmul.comp → spirv.h), Vulkan cargado al arrancar
  src/modelos/modelo.*      Qwen2/3, Qwen3 MoE, Qwen3.5 (DeltaNet), DeepSeek/Kimi (MLA)
  src/cocina/cocina.*       🥫🧑‍🍳🏃🔮 despensa, ayudante, pasaplatos y adivino; huecos de expertos en la VRAM; modo agente
  src/cocina/turnos.*       turnos de los expertos entre la gráfica y la RAM (en C++, o en Rust si se compila con él)
  rust/turnos/              los mismos turnos escritos en Rust
  src/cocina/adivino/        código de terceros (ver AVISOS.md): RouterLookahead v2 y page_cache_drop
  src/cocina/prefill/        código de terceros (ver AVISOS.md): reparto CPU/gráfica del prompt y trozos del prompt
  src/tokenizador/          BPE propio + Unicode de llama.cpp
  src/charla/               conversación: plantilla Jinja del modelo, memoria entre turnos, muestreo, <think>
  herramientas/             pruebas: nucleo-prueba, tok-prueba, charla-prueba, gpu-prueba, gguf-ver
  AVISOS.md                 de dónde viene lo copiado y sus licencias
scripts/extraer_repack.py   vuelve a copiar los núcleos "repack" de una versión nueva de ggml
scripts/generar_creador_plugins.py   mete plantillas/ en web/plugins.html y saca las copias de herramientas/
cmake/incrustar.cmake       mete plugins/ y plantillas/ dentro del programa

## Probado y no probado

**Pruebas automáticas en Windows, macOS y Linux** (`.github/workflows/pruebas.yml`, en cada cambio): instala con los
instaladores de verdad (en Windows, `instalar.ps1` con Windows PowerShell 5.1 y Visual Studio; en macOS, Apple Silicon) y
pasa `pruebas/probar.py`: las órdenes, las carpetas `Modelos`/`UserAndChats` y su migración, cada plugin de serie con cada
uno de sus lenguajes, crear plugins en todos los lenguajes instalados y en cadena, chatear con los dos motores, el motor
propio contra las salidas de llama.cpp, el motor mixto (mismo texto que el propio, leído por llama.cpp), que repetir da
la misma salida, el adivino, `config` (guardar, validar, aplicar y que la orden mande), el autocompletado de bash y
PowerShell, `actualizar`, el alias `cece` y la sintaxis de todos los `.ps1`. Usa una carpeta de datos con espacio y «é» en
el nombre. Los modelos de prueba (diminutos) están en la rama `datos-pruebas`. Para pasarlas a mano:
`python pruebas/probar.py --modelos <carpeta con los GGUF de prueba>`.

**Motor propio:** ver la sección 🧠 (logits, tokenizador, plantilla y salida idénticos a llama.cpp en la CPU y en
la gráfica por software, con AddressSanitizer, UBSan y ThreadSanitizer sin avisos). En las pruebas automáticas da lo
mismo que llama.cpp también compilado con MSVC en Windows y en ARM (Apple Silicon). No probado en una gráfica de verdad.

**Probado en Linux**, con la CPU y con Vulkan (sobre un dispositivo de software), usando modelos GGUF de prueba: uno
denso, uno MoE (también partido en 3 archivos), un MoE de 1 GB para medir, y modelos aleatorios de llama.cpp de las
arquitecturas qwen3moe, qwen35moe (híbrida, con cabeza MTP dentro y aparte), deepseek2 y glm4moe. Funcionan:

- la versión universal: carga los backends como bibliotecas aparte y funciona copiada a otra carpeta o desde un enlace;
- la detección de gráficas, probada con 23 casos simulados: RTX vista por CUDA y por Vulkan, Radeon por ROCm y por
  Vulkan, Arc Pro B50 por SYCL y por Vulkan, dos tarjetas iguales, Strix Halo con y sin dedicada, y fichas de RTX 20 a
  50, RX 5000 a 9000, Arc A/B y Apple;
- las medidas de la RAM y de la conexión RAM→GPU, y `--backend`, `--gpu` y `--cpu`;
- instalar un archivo propio, y buscar un modelo que no está, añadirlo al catálogo y descargarlo por partes;
- analizar el GGUF, el plan de memoria y el reparto automático;
- chatear, guardar y continuar chats (también los abiertos con la ruta de un `.gguf`);
- la decodificación especulativa (MTP dentro y aparte, n-gramas, el control automático) y los checkpoints de los
  modelos híbridos, también por el camino de la GPU (Vulkan por software);
- guardar y recuperar el contexto (también con modelos híbridos y con cabeza MTP), Ctrl+C para salir guardando, el
  contexto lleno sin releer, el presupuesto de razonamiento y los tres modos de carga;
- todo lo anterior compilado con AddressSanitizer y UBSan, sin errores;
- `instalar.sh` de principio a fin.

Hugging Face está bloqueado desde mi entorno, así que la búsqueda y la descarga se probaron contra un servidor que imita
su API.

**Sin probar:**

- gráficas reales con CUDA, ROCm, SYCL o Metal;
- Windows y macOS con gráfica (las pruebas automáticas usan máquinas sin GPU: CPU en Windows, Apple Silicon virtual en
  macOS);
- los caminos `hip` y `sycl` de los scripts;
- descargas reales y modelos grandes de verdad;
- la velocidad real de la cabeza MTP: los modelos de prueba tienen cabezas aleatorias, que no aciertan nunca (sirven
  para probar que funciona y que el motor la apaga cuando no compensa);
- la mejora de los lotes de 2.048 tokens en una GPU de verdad. En la GPU por software (que no tiene que subir nada por
  PCIe) fue más lenta; si en tu equipo lee peor el prompt, usa `--lote 512`.

Las velocidades que enseña el plan son estimaciones aproximadas.

Si `qwen3.8-flash-next` no carga con los archivos de ISTA-DASLab, usa los de Unsloth:
`instalar hf:unsloth/Qwen3.8-Flash-Next-GGUF`.
