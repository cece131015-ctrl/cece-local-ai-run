# 👨‍🍳 cece-local-ai-run

Motor de IA local para la terminal de **Windows, macOS y Linux**. Desde la 2.0 trae **su propio motor** (`nucleo/`), que
no depende de llama.cpp: lee el GGUF, calcula en la CPU y en la gráfica (Vulkan) y guarda los expertos en
una "cocina" que **adivina qué expertos hará falta** y los sube a la RAM y a la gráfica antes de que se pidan.
llama.cpp sigue dentro solo como respaldo para los modelos que el motor propio aún no sabe ejecutar. Además:

- guarda todos los chats;
- instala modelos de Hugging Face;
- si pides un modelo que no está en el catálogo, lo busca, lo añade al catálogo, lee su GGUF y deduce qué necesita.

| Rol | Pieza | Qué hace en el motor |
| --- | --- | --- |
| 🍳 **Cocinero** | GPU | El tronco del modelo, el KV y una **caché de los expertos más usados** |
| 🧑‍🍳 **Ayudante** | RAM | Los expertos (MoE) o las capas que no caben en la GPU |
| 🏃 **Pasaplatos** | CPU | Calcula en la RAM parte de los fallos de la caché, a la vez que la GPU |
| 🥫 **Despensa** | SSD | El modelo mapeado en memoria y las tablas n-grama/Engram, que se leen por filas |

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

## Uso

```text
cece-local-ai-run instalar qwen3.8-27b          descarga la cuantización que cabe en tu equipo
cece-local-ai-run chat                           conversa (con el modelo por defecto)
cece-local-ai-run chat --continuar 1             sigue el último chat
cece-local-ai-run chats                          lista los chats guardados
cece-local-ai-run modelos                        el catálogo (✓ = instalado)
cece-local-ai-run instalar "otro modelo"         no está en el catálogo → lo busca y lo añade solo
cece-local-ai-run instalar hf:unsloth/Qwen3.8-27B-GGUF:IQ3_XXS   un repo y una cuantización concretos
cece-local-ai-run instalar D:\modelos\mio.gguf   un archivo tuyo
cece-local-ai-run analizar qwen3.8-flash-next    qué necesita y cómo lo repartiría
cece-local-ai-run actualizar                     pone al día repos y cuantizaciones del catálogo
cece-local-ai-run equipo                         la GPU, la RAM y la CPU que ve el motor
cece-local-ai-run bench qwen3.8-flash-next       mide los tok/s de verdad en tu equipo
cece-local-ai-run comprimir qwen4-35b-a3b Q4_K_M  pasa un modelo BF16/F16 a menos bits (el original se queda)
cece-local-ai-run config                         ajustes por defecto (también: cece config contexto 16384)
cece-local-ai-run chat openai:gpt-5.5            un modelo por API key (claves poner openai), con los mismos niveles
cece-local-ai-run actualizar programa            pone al día el programa y sus herramientas
```

Dentro del chat: `/nuevo`, `/chats`, `/abrir N`, `/borrar N`, `/sistema TEXTO`, `/pensar no|bajo|medio|alto|extra|max|xmax|N`, `/pensar personalizado ENTRADA SALIDA`,
`/temp 0.7`, `/plan`, `/salir`. Termina una línea con `\` para escribir varias líneas. **Ctrl+C** corta una respuesta;
si no hay respuesta en marcha, sale guardando el chat y su contexto.

## 🔧 3.12.1: revisión y arreglos

- Al cerrar, los pesos que el motor propio subió a la gráfica se liberan antes de cerrarla (antes se quedaban sin
  liberar hasta salir del programa), y también la tubería de la activación de los expertos.
- Revisado con AddressSanitizer, UndefinedBehaviorSanitizer y LeakSanitizer (chat con los dos motores, modo chat y
  agente, borrador propio, escritura especulativa, núcleo Q4_K y compactación): sin errores ni fugas.
- Avisos de licencias al día (Hermes Agent y ik_llama.cpp) y lista de archivos completa.

## 🤖 3.12: modo chat y modo agente

Cómo reparte el motor propio los expertos entre la gráfica y la RAM (`--modo chat|agente`, o
`cece-local-ai-run config modo agente` para dejarlo puesto):

- **💬 chat** (lo normal): los expertos activos de cada token se turnan en la gráfica, y los que no se usan esperan en
  la RAM. Es lo que había hasta ahora.
- **🤖 agente**: la VRAM se llena desde el principio con los expertos que más usa ese modelo en tus tareas (el perfil
  de otras veces). Se quedan ahí: lo que decide quién sigue en la gráfica recuerda 8 veces más tiempo, así que no se
  cambian por uno que sale una vez. Los activos que no estén entran si son más usados que alguno de los de dentro. Lo
  que no cabe, en la RAM.
- En la gráfica de software de la máquina de pruebas, con un prompt corto, el modo agente subió menos expertos por
  token (119 frente a 165). La diferencia real se ve en tareas largas con gráfica de verdad.

## 🗜 3.11: compactación como Hermes Agent y contexto en la RAM

- **Compactación de la conversación** (adaptada de [Hermes Agent](https://github.com/NousResearch/hermes-agent), de
  Nous Research, licencia MIT): cuando la conversación casi no cabe en el contexto (más del 85 % con lo que se guarda
  para responder), ya no se olvidan los mensajes antiguos. El propio modelo los resume con una estructura fija (tarea
  pendiente, objetivo, preferencias, lo hecho, estado, decisiones, errores y datos exactos). Los mensajes recientes se
  quedan tal cual y el resumen se actualiza en cada compactación, sin rehacerlo.
  - El resumen va en las instrucciones de sistema marcado como «solo referencia», para que el modelo responda solo al
    último mensaje.
  - Si el modelo no consigue resumir, se usa un resumen de respaldo hecho sin él.
  - `/compactar` lo hace en el momento.
  - El chat se guarda entero: solo cambia lo que ve el modelo.
- **Contexto en la RAM mientras el programa está abierto:** al cambiar de chat (`/nuevo`, `/abrir`), el contexto del
  que dejas se queda en la RAM y no se escribe en el disco. Al cerrar, todos van al disco, y al volver a abrir el
  programa se leen de ahí. Si un contexto no cabe en un tercio de la RAM libre, va al disco directamente.

## ⚡ 3.10.1: ik_llama.cpp lee con sus pesos reordenados

- Si sobra RAM (el modelo cabe dos veces y algo, la misma regla que ya usaba llama.cpp), ik_llama.cpp lee con una
  copia de los pesos reordenada para sus núcleos. Esa copia ocupa en RAM lo mismo que el modelo, así que con modelos
  grandes no se hace. `CECE_IK_SIN_REORDENAR=1` la apaga.
- **Medido en la máquina de pruebas** (2 núcleos, MoE de prueba de 1 GB, prompt de 512): la lectura pasa de ~610 a
  ~700–720 tok/s. ik_llama.cpp solo llega a ~780; el resto es pasar la memoria al motor propio y que este calcule el
  último token.

## ⚡ 3.10: borrador propio y núcleo Q4_K más rápido

- **Borrador propio** (modelos MoE sin capas recurrentes: Qwen3 MoE, DeepSeek/Kimi, Mixtral…): cuando lo ya escrito no
  da pistas, el mismo modelo propone los tokens siguientes con 3 de cada 8 expertos y solo con los tokens probables (los
  de la conversación y los 8192 más frecuentes). Después, el modelo entero los comprueba todos de una vez. El texto sale
  igual, token a token.
- **Solo cuando compensa:** mide cuánto tarda de verdad cada token con el borrador y sin él, y solo lo usa si va más
  rápido. Cada 32 tokens lo vuelve a probar, porque el texto cambia. `--especulativa ngram` lo apaga.
- **Núcleo Q4_K:** las escalas de cada bloque se sacan sin pasar por la pila. Calcula ~40 % más por núcleo y da el
  mismo resultado bit a bit.
- **Medido en la máquina de pruebas** (2 núcleos, sin gráfica, el MoE de prueba de 1 GB): escribe a ~62–66 tok/s, igual
  que antes. Allí manda la RAM: lee 26 GB/s y cada token necesita 266 MB. El borrador acierta el 95 %, pero allí no
  compensa (cada borrador cuesta 0,4 tokens, y comprobar 4 tokens cuesta como 1,6), así que no lo usa. Con más núcleos,
  más RAM por segundo o la gráfica, sube la velocidad. Para saberla en tu equipo: `cece-local-ai-run bench <modelo>`.

## 🔀 3.9.1: ik_llama.cpp lee todos los tokens y el motor propio escribe todos

- **Es lo normal** (`--leer ik`, sin poner nada): ik_llama.cpp lee todos los tokens de cada prompt, también los
  mensajes cortos, y el motor propio escribe todos los de la respuesta. `--leer auto` vuelve a elegir el más rápido;
  `--leer cece` hace que lea el propio.
- **Más modelos:** además de Qwen, Llama y Mistral, ahora intenta DeepSeek/Kimi (MLA: se pasa la K comprimida) y los
  Qwen híbridos (Qwen3-Next, Qwen3.5/3.6: también el estado de sus capas recurrentes).
- **Comprobado con cada modelo, una vez:**
  - Primero se abre aparte, por si ik_llama.cpp se para con un modelo que no conoce.
  - Después se lee un texto corto con los dos motores y se compara la memoria que dejan, capa a capa.
  - Si no coincide, lee el motor propio y lo dice. El resultado se guarda en `perfiles/<modelo>.ik`.
- Si ik_llama.cpp no está (en Mac, por ejemplo), lee llama.cpp; y si tampoco puede, el propio.

## 🔀 3.9: lee ik_llama.cpp, escribe el motor propio, turnos en Rust y modelos por API key

- **ik_llama.cpp lee el prompt y el motor propio escribe la respuesta.** [ik_llama.cpp](https://github.com/ikawrakow/ik_llama.cpp)
  tiene núcleos de CPU muy rápidos para leer muchos tokens a la vez. Va en una biblioteca aparte (`cece_ik`, carpeta
  `lector-ik/`) con su propio ggml escondido, así que no choca con el llama.cpp del programa (que sigue en b12931).
  Los instaladores la compilan solos (`cmake --build build --target cece-ik`) en Windows y Linux. En Mac aún no
  compila. Si no se puede compilar, o la CPU no tiene lo que se usó al compilarla, el prompt lo lee llama.cpp como antes.
  - `--leer auto` (lo normal): ik_llama.cpp o el motor propio, el que mida más rápido en tu equipo.
    `--leer ik` lo fuerza, `--leer llama` usa llama.cpp y `--motor mixto` usa ik_llama.cpp si está.
  - Solo se copia la memoria de los tokens nuevos (no la del chat entero), y lo que escribió la IA se le pasa a
    ik_llama.cpp sin volver a leerlo.
  - Medido aquí (2 núcleos AVX-512, banco MoE Q4_K_M, 512 tokens de prompt):

    | Lee el prompt | tok/s |
    |---|---|
    | llama.cpp b12931 | 292 |
    | motor propio | 441 |
    | **ik_llama.cpp** | **851** |

    Con pesos F16 el texto sale igual lo lea quien lo lea (misma huella).
- **Turnos de la gráfica y la RAM en cada token** (en **Rust**, `nucleo/rust/turnos`):
  - Los expertos activos de cada token se calculan en la gráfica y los demás esperan en la RAM. Se van turnando
    según lo que pida cada token.
  - Si un experto no está en la VRAM, el programa decide si subirlo (echando a uno más frío) o calcularlo en la CPU a
    la vez. Elige lo que haga terminar antes a los dos, con precios fijos (bus, VRAM y CPU).
  - **El adivino entra un poco:** antes de llegar a la capa siguiente, sube a la gráfica hasta 2 de los expertos que
    da por seguros, mientras la CPU calcula la atención. Con la gráfica por software, de 95 subidos por adelantado se
    usaron 94. `CECE_ADELANTO=N` cambia cuántos (0 lo apaga).
  - El reparto se hace con enteros y siempre igual: el mismo texto en cada ejecución.
  - Si no hay Rust (cargo), va una versión en C++ que decide exactamente lo mismo (`nucleo-prueba --turnos` compara
    20 000 casos). El instalador de Windows ofrece instalar Rust con winget.
- **☁️ Modelos por API key**, con los mismos niveles de razonamiento (`--pensar bajo|medio|alto|extra|max|xmax|N`
  y `personalizado`):

  ```text
  cece-local-ai-run claves poner openai            te pide la clave sin que se vea (o la variable OPENAI_API_KEY)
  cece-local-ai-run claves                         qué claves hay · claves probar P · claves modelos P · claves quitar P
  cece-local-ai-run chat openai:gpt-5.5 --pensar medio
  cece-local-ai-run chat anthropic:claude-sonnet-5-5 --pensar extra
  cece-local-ai-run chat google:gemini-3.1-pro-preview · kimi:kimi-k3 · deepseek:deepseek-v4-pro
  ```

  | Nivel | OpenAI | Anthropic | Google | Kimi / DeepSeek |
  |---|---|---|---|---|
  | no | effort none | thinking off, effort low | thinkingLevel low (2.5: 0) | thinking off / effort low |
  | bajo (1024) | low | effort low | low (2.5: 1024 tokens) | low |
  | medio (4096) | medium | medium | medium (2.5: 4096) | high |
  | alto (12000) | high | high | high (2.5: 12000) | high |
  | extra (20000) | xhigh | xhigh | high (2.5: 20000) | high |
  | max / xmax | max | max | high (2.5: el máximo) | max |

  - Los Claude 4.5 y anteriores reciben el presupuesto en tokens (`budget_tokens`); los nuevos, thinking adaptativo.
  - Si la API enseña el razonamiento y se pasa del presupuesto del nivel, se corta y el modelo responde con lo
    pensado, como con los modelos locales.
  - Si un modelo no admite un valor (por ejemplo `max`), se baja un escalón y se avisa.
  - Las claves se guardan en `UserAndChats/claves.json`, solo legible por tu usuario. Nunca van en la línea de órdenes
    de curl (se verían en la lista de procesos). Las variables de entorno mandan sobre lo guardado. Para otra dirección
    (un proxy, por ejemplo): `--url` o `OPENAI_BASE_URL`, `ANTHROPIC_BASE_URL`, `GEMINI_BASE_URL`, `MOONSHOT_BASE_URL`
    y `DEEPSEEK_BASE_URL`.
  - Los chats, la memoria y los plugins funcionan igual que con un modelo local.

## 🎯 3.8: precisión estricta, gráfica y RAM a la vez, y modelos gigantes sin cierres

- **Precisión estricta** (`--precision estricta`, o `config precision estricta`): el texto sale igual que con
  llama.cpp, porque calcula llama.cpp. La memoria K/V va siempre en 16 bits, como en llama.cpp de serie (nunca en 8),
  y solo se usan atajos que no cambian ni un número: la especulativa da el mismo texto con y sin ella.
  - Sin esa opción, el motor propio hace las mismas cuentas enteras que llama.cpp. Con pesos F16/F32 da los mismos
    200 tokens que llama.cpp en todas las arquitecturas probadas. Con pesos comprimidos suma los decimales en otro
    orden (diferencias de 1e-7), y en un empate puede elegir otro token, igual que llama.cpp consigo mismo al cambiar
    flash attention o la K/V.
- **La gráfica y la RAM calculan a la vez, sin esperar turno:**
  - Los expertos que llegan a la VRAM se suben desde el hilo de la gráfica, en el mismo envío que el cálculo.
    Mientras tanto, la CPU calcula los suyos (antes la CPU esperaba a que acabara la subida).
  - Hay un hilo fijo para la gráfica (antes se creaba uno por capa y token).
  - Cada FFN (experto, compartido o capa densa) va en un solo envío: gate·up, activación (shader nuevo) y down.
  - q, k y v (y las proyecciones de DeltaNet y MLA) también van juntas: la mitad de envíos por token (111 → 56 en el
    banco MoE).
  - Mientras se suben a la gráfica los pesos densos, la RAM ya va trayendo los expertos más usados.
- **Mismo texto en cada ejecución con gráfica:** qué expertos calcula la gráfica se decide de una vez por capa, en
  orden, sin depender de cuál llegó antes a la RAM ni del perfil de otras veces.
- **Modelos gigantes (DeepSeek, Kimi, Qwen) más grandes que la RAM:**
  - Antes, la caché de expertos podía comerse casi toda la RAM y el sistema cerraba el programa.
  - Ahora deja sitio para los pesos densos, la memoria del contexto y un margen. Se avisa si pediste más de lo que cabe.
  - Si el modelo lo ejecuta el motor propio, ya no se mide con llama.cpp: arranca antes y no se cierra con modelos que
    esta versión de llama.cpp no sabe preparar.
  - Medido aquí con un «mini-Kimi» (deepseek2 con MLA, 80 expertos, 8,8 GB en 7,7 GB de RAM libre, solo CPU):

    | | Escribir | Leer |
    |---|---|---|
    | antes | se cerraba (sin memoria) | — |
    | llama.cpp b12931 | 7,0 tok/s | 26 tok/s |
    | cece 3.8 | 7,3 tok/s | 31 tok/s |

  Con modelos que no caben en la RAM, la velocidad la marca el SSD.
- **Arreglado un cierre que pasaba de vez en cuando con muchos núcleos** (de los que se ven en un Ryzen de 16 hilos
  o en un Mac). Si un hilo de la CPU se quedaba parado justo entre dos repartos, podía contar como hecho un trabajo
  ajeno, y el programa seguía antes de que los demás acabaran. Con 2 hilos no pasa nunca. Ahora cada hilo lee de una
  vez qué reparto es y cuántos trabajan en él. Forzando ese momento, antes fallaban 65 de cada 3000 repartos y ahora
  ninguno.

## ⚡ 3.7: escritura especulativa siempre activada, también en modelos híbridos

- **Va sola, sin pedir nada**, con los dos motores. Antes el motor propio la apagaba en los modelos con capas
  recurrentes (Qwen3.5, Qwen3.6, Qwen3-Next: DeltaNet + atención). Ahora también se usa con ellos.
- **Mismo texto, token a token.** Si un token propuesto falla, el estado de las capas recurrentes vuelve atrás:
  se recupera el de antes de comprobar y se rehacen solo los tokens aceptados, con las mismas cuentas. Al acabar cada
  respuesta se deshace lo que quedó sin confirmar. `charla-prueba modelo.gguf --especulativa-igual` lo comprueba,
  también proponiendo en cada token para forzar muchos rechazos.
- **Medido aquí** (híbrido de prueba qwen35moe, 2 núcleos, misma huella con y sin):

  | | Escribir |
  |---|---|
  | sin especulativa | ~155 tok/s |
  | con especulativa (por defecto) | ~285 tok/s |

  Cuánto sube depende de cuánto se repita el texto; si no compensa, propone menos o nada.
- Se sigue pudiendo apagar con `--sin-especulativa` o `--especulativa no`.

## 💭 3.6: niveles de razonamiento y personalizado

- Niveles: `bajo` = 1.024 tokens, `medio` = 4.096, `alto` = 12.000 (por defecto), `extra` = 20.000, `max` = 56.000,
  `xmax` (sin límite y repasa) y `no`.
- `personalizado`: eliges los tokens de entrada (leer) y de salida (escribir), con `--entrada N --salida N` o
  `/pensar personalizado ENTRADA SALIDA`.
- Cada nivel abre el chat con contexto suficiente para su razonamiento, si el modelo y la memoria dan. Si no, lo dice y
  piensa hasta donde quepa.
- Con un modelo que razona, se deja sitio para el razonamiento entero: los mensajes viejos se olvidan antes.
- El motor propio ya no puede pedir más memoria de la que hay para el contexto: su caché va como mucho al 40 % de la
  RAM libre, como con llama.cpp.

## 🧠 3.5: adivino más certero, piensa sin cortes y misma calidad

**Adivino de expertos.** La adivinanza afinada usa la media de la atención de los últimos tokens, no solo la del
anterior. Lleva un margen por capa y ensancha el margen cuando el token se sale de lo normal.

| Texto | Antes: adivina / acierta | Ahora: adivina / acierta |
| --- | --- | --- |
| Prompt corto | 99,90 % / 83,6 % | 99,87 % / 94,4 % |
| Prompt del banco | 99,88 % / 87,0 % | 99,89 % / 92,1 % |
| Un token repetido | 99,95 % / 96,4 % | 99,94 % / 96,6 % |

- Con la cocina a medias, el 100,0 % de los expertos que hacían falta ya estaban en la RAM.
- Con el prompt corto, al traer menos expertos de sobra, escribió a 62 tok/s en vez de 28.
- **100 % adivinado con un 99,5 % de acierto no se puede.** El enrutador de una capa depende de la atención de esa
  misma capa, que aún no está calculada. Con lo que se sabe antes, ni eligiendo el mejor margen para cada token se
  pasa del 89-97 % de acierto.
- **La adivinanza nunca cambia el resultado.** Solo adelanta la carga de expertos; los que se usan los elige siempre el
  enrutador de verdad. Si faltó alguno, se espera a que llegue.

**Piensa todo lo que haga falta.** El razonamiento ya no se corta antes de su nivel. Solo se cierra si el contexto
se va a acabar, para que quepa la respuesta, y entonces lo avisa: «razonamiento cerrado tras N tokens: se acababa el
contexto». (Desde la 3.6 cada nivel tiene sus tokens: mira «Niveles de razonamiento» más abajo.)

**Misma calidad con la aceleración** (lo comprueban las pruebas):

- La escritura especulativa da exactamente el mismo texto que sin ella, también al azar (temperatura 0,8, misma
  semilla). Lo comprueba `charla-prueba modelo.gguf --especulativa-igual`.
- Un token da el mismo resultado bit a bit solo o en una tanda.
- Los núcleos AVX-512 dan las mismas sumas que ggml.
- Ningún token se salta: cada token escrito sale del modelo con sus logits.

**Velocidad.**

- Al leer el prompt, cada token se cuantiza una vez (antes, una vez por experto).
- La entrada se ordena para el núcleo una sola vez (antes, en cada llamada).
- La atención va de 8 en 8 tokens.
- En el motor, leer 512 tokens pasó de 1356 a ~1200-1250 ms (de 378 a 410-430 tok/s).
- En el programa entero la diferencia con la 3.4 queda dentro de lo que varía la máquina (±8 %). Lee 390-430 tok/s.
- Escribir no cambia: 56-59 tok/s sin especulativa, 68-70 con ella en respuestas de 128 tokens y ~100 en respuestas de
  512 (el texto del banco se repite y la especulativa acierta mucho).
- **450 leyendo y 150 escribiendo no se alcanzan en esta máquina.** Escribir está limitado por la memoria (~257 MB por
  token a 22 GB/s, techo de unos 85 tok/s sin especulativa). Leer lo limitan los núcleos y los 2 núcleos de CPU.

## ⚡ 3.4: núcleos AVX-512 propios y escritura especulativa que aprende

- **Núcleos propios para Q4_K, Q6_K, Q8_0 y Q5_0** (los formatos de un Q4_K_M), con AVX-512. Cada fila de pesos se
  desempaqueta una vez y sirve para 1-8 tokens a la vez. Dan las mismas sumas que ggml: la diferencia relativa es menor
  de 1e-6. Lo compruebas con `nucleo-prueba modelo.gguf --comparar-nucleos`, y las pruebas lo hacen solas.
  - Comprobar 4 tokens de la escritura especulativa cuesta un 24 % menos.
  - Leer el prompt va un 8-10 % más rápido.
  - Sin AVX-512 se usan los de ggml, como antes.
- **La escritura especulativa aprende cuánto acierta.**
  - Cada token propuesto lleva su seguridad: cuántas veces vino después de lo mismo.
  - El motor aprende cuánto acierta cada nivel de seguridad y cuánto cuesta comprobar 1 + L tokens. Con eso propone los
    que más tokens dan por segundo.
  - Si el texto no se repite, deja de proponer solo. Lo aprendido se guarda entre respuestas.
- **RoPE una vez por token**, y no una vez por cabeza.
- **Mejor reparto entre hilos** en la atención y en los expertos al leer el prompt.

**Velocidad, en la misma tanda** (banco MoE, prompt 512, escribe 128; mediana y mejor de 6):

| | Leer prompt | Escribir |
| --- | --- | --- |
| llama.cpp b12931 | 271 tok/s (mejor 286) | 26 tok/s (mejor 31) |
| cece 3.4, sin especulativa | 317 tok/s (mejor 394) | 52 tok/s (mejor 59) |
| **cece 3.4** | **331 tok/s (mejor 379)** | **67 tok/s (mejor 73)** |

En esta tanda la máquina iba lenta: el mismo llama.cpp dio 287 en la tanda de la 3.3. Por eso 3.3 y 3.4 se midieron
también por parejas, una justo detrás de la otra y leyendo con el motor propio (`--leer cece`):

- Respuestas de 512 tokens: la 3.4 lee un 8 % más rápido y escribe un 7 % más rápido.
- Respuestas de 128 tokens: quedan iguales (±3 %, lo que varía la máquina). La especulativa necesita algo de texto
  para aprender.
- Solo el motor, sin el resto del programa: leer va un 8-10 % más rápido y escribir un 6 % más rápido.

En los ratos en que la máquina va rápida, la 3.4 lee 380-415 tok/s y escribe 73-85 tok/s.

**120 tok/s escribiendo no se alcanza en esta máquina.** Cada token lee unos 257 MB:

- 128 MB de la capa de salida (vocabulario de 152 000 palabras);
- unos 100 MB de expertos;
- 24 MB de atención.

Con 22 GB/s de memoria, el techo es de unos 85 tok/s, y el motor llega al 70-80 % de ese techo. La escritura
especulativa lo sube un 30-60 %, pero el texto del banco solo es previsible en un 75 % de los tokens.

## 🔮 3.3: adivino casi exacto

El adivino trae de antemano los expertos que va a usar cada capa (sirve cuando no caben todos en la RAM: `--ram-expertos`).
Ahora casi nunca falla y apenas trae de más:

| Banco (MoE de 64 expertos, 8 por token), 400 tokens | Adivina de lo elegido | De lo que adivina, acierta | Expertos por capa |
| --- | --- | --- | --- |
| 3.2 (`--adivino-extra 4`, el valor de entonces) | 98,4 % | ~65 % | 12 |
| **3.3, token a token** | **99,95 %** | **95 %** | 8,3 |
| 3.3, con la escritura especulativa (lo que ve la cocina) | 99,9 % | 87 % | — |

- **Margen por dudas en vez de expertos fijos de más.** La afinada pide los 8 del enrutador y además solo los dudosos:
  los que quedan a menos de `margen` errores típicos del octavo. El error típico se mide en cada capa, comparando lo
  adivinado con lo que elige de verdad. El margen se ajusta solo: sube con cada fallo y baja poco a poco, hasta fallar
  1 de cada 2000.
- **La temprana solo pide lo seguro** (a más de medio error típico por encima del octavo). Da más tiempo para traerlo y
  acierta el 97 %. Lo que falte lo pide la afinada.
- **Errores arreglados:** las «pistas» aprendidas (token anterior, uso reciente) estropeaban la afinada: bajaba del 99 %
  al 92 %. Ya no se usan. La adivinanza de dos capas por delante (L+2) acertaba solo el 63-75 % y llenaba la cocina de
  expertos que no servían; ya no se hace. Tras comprobar borradores, el adivino usaba la atención del último borrador,
  aunque se hubiera rechazado; ahora usa la del último token aceptado. Y el primer token tras leer el prompt ya tiene
  esa atención.
- `--adivino-extra` sigue existiendo (expertos fijos de más), pero ahora vale 0 por defecto.

**Velocidad, en la misma tanda** (mediana y mejor de 6):

| | Leer prompt | Escribir |
| --- | --- | --- |
| llama.cpp b12931 | 287 tok/s (mejor 292) | 29 tok/s (mejor 35) |
| cece 3.3, sin especulativa | 341 tok/s (mejor 361) | 55 tok/s (mejor 63) |
| **cece 3.3** | **340 tok/s (mejor 361)** | **64 tok/s (mejor 73)** |

145 tok/s escribiendo no es posible en esta máquina: con 2 núcleos y 20-25 GB/s de memoria, el techo de este modelo
es de 73-91 tok/s (ver 3.2). Con la cocina a 400 MB (la mitad de los expertos en RAM) escribe igual de rápido que con
todo en RAM.

## 🗜️ 3.2: comprimir modelos y leer más rápido

**Comprimir un modelo** (cuantizarlo) sin salir del programa, con el cuantizador de llama.cpp:

```
cece-local-ai-run comprimir qwen4-35b-a3b                     # BF16 → Q4_K_M (lo recomendado)
cece-local-ai-run comprimir qwen4-35b-a3b Q6_K --borrar-original
```

- De un modelo del catálogo coge la copia más precisa que haya en `Modelos/<id>/` (por ejemplo la BF16 descargada),
  mira que quepa en el disco, escribe en `Modelos/<id>/<CUANT>/` y lo deja instalado: `chat <id>` ya usa el comprimido.
- El original se queda (bórralo con `--borrar-original`). También vale un `.gguf` cualquiera: `comprimir archivo.gguf Q5_K_M`.
- Tipos: Q8_0, Q6_K, Q5_K_M, Q5_K_S, Q4_K_M, Q4_K_S, IQ4_XS, IQ4_NL, MXFP4_MOE, Q4_0, Q3_K_L, Q3_K_M, Q3_K_S, Q2_K.
  IQ1/IQ2 necesitan una matriz de importancia: esos, mejor descargarlos ya hechos con `instalar`.
- Un modelo que dejes en la carpeta de su id (`Modelos/qwen4-35b-a3b/BF16/…`, también partido en trozos) cuenta ya como
  instalado: sale con ✓ en `modelos` y se usa por su id.

| Banco (2 núcleos, MoE de 1 GB Q4_K_M, prompt 512, 128 tokens; mediana y mejor de 6, misma tanda) | Leer prompt | Escribir |
| --- | --- | --- |
| llama.cpp b12931 | 257 tok/s (mejor 308) | 27 tok/s (mejor 31) |
| cece 3.2, sin especulativa | 310 tok/s (mejor 356) | 50 tok/s (mejor 58) |
| **cece 3.2** | **320 tok/s (mejor 363)** | **57 tok/s (mejor 65)** |
| cece 3.2, `--leer auto` (lo normal) | 314 tok/s (mejor 341) | 61 tok/s (mejor 71) |

Con el motor propio solo y alternando 3.1 y 3.2 en la misma tanda (8 veces cada uno): leer 312 → 333 tok/s (+7 %).
Escribir queda igual (48 → 53, dentro del ruido).

**¿Y 90 tok/s escribiendo?** En esta máquina no se puede. Cada token lee ~274 MB: salida 128 MB, expertos 105 MB,
atención y K/V 41 MB. La memoria da 20-25 GB/s con 2 núcleos, así que el techo es de 73-91 tok/s aunque todo fuera
perfecto, y el motor ya va a ~85 % de ese techo. La especulativa solo suma cuando el texto se repite: en este banco,
1,1-1,3 veces. En un equipo con más ancho de banda de memoria (DDR5 de dos canales, más núcleos), el techo sube en
proporción.

Qué cambió en el motor:

- **Atención con AVX-512:** las puntuaciones salen de 16 filas de K a la vez, sumadas en árbol al final, y la salida
  lleva 64 valores por consulta en registros. El núcleo de la atención al leer el prompt baja un 21 %. El error frente a
  un cálculo en double es de 2·10⁻⁷, el mismo que con AVX2. Los logits ya no salen bit a bit iguales que con AVX2 (las
  sumas van en otro orden), pero con y sin especulativa el texto sigue siendo idéntico.
- **Comprobar pocos tokens fila a fila:** con menos de 16 tokens (los 2-9 que comprueba la especulativa, o un experto
  con pocos tokens) ya no se reordenan los pesos para el núcleo de bloques. Comprobar 4-6 tokens cuesta ~15-20 % menos.
- **SiLU vectorial** (8 a la vez, la de ggml) en los expertos y en la FFN densa.

Errores arreglados:

- Un búfer `thread_local` de la multiplicación con pesos F16/BF16 se usaba sin construir en los hilos de trabajo y no
  se liberaba nunca. Era comportamiento indefinido; lo encontró AddressSanitizer.
- Los modelos puestos en `Modelos/<id>/` no se encontraban por su id.
- La lista de modelos sueltos enseñaba solo el tamaño de la primera parte de un modelo partido, y con el nombre
  «…-00001-of-00003». Ahora sale el tamaño total y el nombre sin el sufijo, que también vale para usarlo.
- `--leer auto` guardaba sus medidas con la firma de la 3.1. Ahora vuelve a medir con la versión nueva.

Comprobado: los cuatro modelos de prueba dan lo mismo que llama.cpp (diferencia ≤ 1,2·10⁻⁷, IGUAL), con lote y token a
token. AddressSanitizer, UBSan y ThreadSanitizer salen limpios (con cocina de expertos, adivino y especulativa), y
`pruebas/probar.py` pasa entero.

## ⚡ 3.1: más rápido leyendo y escribiendo (mezcla de los dos)

`--leer auto` (lo normal) mezcla los dos: lee el prompt con el motor que vaya más rápido en tu equipo y escribe
siempre con el propio. Mide cada uno dos veces (la primera lee con la caché fría y no cuenta sola), lo apunta en
`perfiles/<modelo>.lectura` y la próxima vez empieza ya con el bueno. Si el propio le saca más de un 15 % a llama.cpp,
ni siquiera abre llama.cpp (ahorra RAM y tiempo de carga). Con otra versión, otro equipo u otro contexto, vuelve a medir.

| Banco (2 núcleos, MoE de 1 GB Q4_K_M, prompt 512, 128 tokens; mediana y mejor de 6) | Leer prompt | Escribir |
| --- | --- | --- |
| llama.cpp b12931 | 277 tok/s (mejor 292) | 32 tok/s (mejor 33) |
| cece 3.0 | 269 tok/s | 45 tok/s |
| **cece 3.1** | **321 tok/s (mejor 346)** | **53 tok/s (mejor 66)** |

Esta máquina de pruebas es una virtual con mucho ruido: el mismo banco va de 50 a 66 tok/s escribiendo según el
momento (en un rato tranquilo, la mediana sin especulativa fue de 66). La comparación justa es la de la misma tanda:
el propio escribe ~1,7 veces más rápido que llama.cpp y lee ~15 % más rápido.

Qué cambió (todo comprobado con el mismo programa, alternando con y sin el cambio):

- **AVX-512** (Intel desde Cascade Lake, AMD Zen 4): copia de los núcleos de ggml compilada con AVX-512 + VNNI, elegida
  al arrancar. Leer el prompt: 261-270 → 330-342 tok/s. Los logits salen idénticos a los de AVX2.
  `CECE_SIN_AVX512=1` la apaga.
- **Pedir la memoria por adelantado** (prefetch) en cada fila de pesos: con filas cortas (los expertos de un MoE) el
  procesador esperaba a la memoria en cada fila. Escribir: 37-46 → 57-65 tok/s; el MoE pasa de ~400 a ~210 µs por capa.
- **Atención de un token por grupos GQA**, con prefetch de K y V: cada fila de K/V se lee una vez por grupo. Con 2048
  tokens de contexto, la atención pasa de 1,4 ms a 0,4 ms por capa (escribir: 27 → 38-43 tok/s).
- **q, k y v en un solo reparto** entre hilos al escribir.
- **Especulativa que mira lo que cuesta:** mide cuánto cuesta comprobar cada token de más (en un MoE, cada uno trae sus
  expertos) y propone los que más tokens den por tiempo, o ninguno si no compensa. El borrador elige lo que vino después
  *más veces* (no solo la última), y ya no mueve memoria al aceptar.

El texto no cambia por ninguno de estos atajos: con o sin AVX-512 y con o sin especulativa sale lo mismo (misma huella
en el banco). Frente a la 3.0 puede cambiar algún decimal, porque la atención de un token ahora suma igual que la del
prompt (y por eso la especulativa acierta más).

## 🔀 3.0: motor mixto, adivino al 95 %, ajustes desde PowerShell y actualizar todo

**Motor mixto: llama.cpp lee, el motor propio escribe.** llama.cpp b12931 lee el prompt (sus núcleos para muchos
tokens a la vez están muy afinados) y su memoria K/V se copia en la del motor propio, que calcula el último token y
escribe la respuesta con su cocina de expertos, el adivino y la especulativa. Los dos mapean el mismo archivo, así que
el modelo no ocupa el doble. Si llama.cpp ya tiene leída parte de la conversación no la relee; si le falta un trozo
grande que el propio sí tiene (la respuesta, un chat recuperado del disco), se lo pasa el propio.

```text
--leer auto    (lo normal) mide los dos y lee el más rápido; cada 12 lecturas vuelve a probar el otro
--leer llama   siempre llama.cpp  (= --motor mixto)
--leer cece    siempre el propio
```

Solo con atención normal (qwen2, qwen3, qwen3moe, llama, mistral3) y si el modelo cabe en la RAM libre; con MLA,
capas recurrentes o un formato que no cuadra lee el propio, sin fallar. **Comprobado:** con pesos F16 el texto sale
idéntico lea quien lea (misma huella, también en las pruebas automáticas de Windows, macOS y Linux). Con pesos
cuantizados cambia algún decimal (llama.cpp guarda la K/V en F16) y el texto puede separarse a la larga, como entre
dos programas distintos.

**Adivino: 95 % de los expertos con `--adivino-extra 4` (el valor por defecto hasta la 3.2).** Tres cambios:

1. **Afinado:** al terminar cada capa, la siguiente se adivina otra vez con el residuo completo (lo que de verdad le
   llega salvo su atención). Lo que falte se trae mientras se calcula esa atención.
2. **La atención del token anterior:** a ese residuo se le suma lo que la atención de esa capa sumó en el token
   anterior (cambia poco de un token al siguiente). También en la adivinanza temprana.
3. **Pistas aprendidas:** los expertos del token anterior y los más usados últimamente suman a la puntuación del
   enrutador con un peso que el motor aprende solo, token a token (perceptrón por parejas). Si no ayudan, su peso baja a 0.

| MoE de 1 GB (64 expertos, 8 por token), cocina de 400 MB | `--adivino-extra 2` | `--adivino-extra 4` | `--adivino-extra 6` |
| --- | --- | --- | --- |
| 2.9: adivina el … % de lo elegido | 76,5 % | 81,2 % | — |
| **3.0** | **93,4 %** | **95,5 %** | **97,1 %** |
| 3.0, de lo que adivina acierta | 55,8 % | 51,3 % | 47,2 % |

«Acierta X % de lo que adivina» nunca puede pasar de k/(k+extra) (8/12 = 67 % con extra 4): adivinar de más es el
precio de no esperar. Medido en un modelo de prueba con pesos aleatorios; en uno de verdad el número cambia (el bench
y `--verbose` lo enseñan: «adivino por token: temprano … afinado … juntos …»).

**Más rápido y siempre igual:**

- **La misma salida en cada ejecución.** Antes la suma de los expertos de un token dependía de cuál llegaba antes del
  SSD, y el texto podía cambiar de una vez a otra. Ahora cada experto deja su salida en su hueco y se suman en orden fijo.
- **Especulativa que se adapta:** propone tantos tokens como suele acertar (en un MoE, comprobar tokens que no valen
  trae expertos de más). En el banco: 31/70 aceptados y 45 tok/s (antes 13/67 y ~34).
- **Sin cocina si los expertos caben holgados en la RAM:** los lee directamente del archivo (leer el prompt: 186 → 225
  tok/s en el banco).

| Banco (2 núcleos, MoE de 1 GB Q4_K_M, prompt 512, 128 tokens) | Leer prompt | Escribir |
| --- | --- | --- |
| llama.cpp b12931 | 287 tok/s | 34 tok/s (29 con su especulativa la 1.ª vez) |
| **cece 3.0** | 269 tok/s | **45 tok/s** (37 sin especulativa) |
| **cece 3.0, mixto** (`--leer llama`) | **277 tok/s** | 38 tok/s |

En esta máquina (2 núcleos) llama.cpp lee solo un 7 % más rápido; con muchos núcleos y AVX-512 la diferencia crece y
`--leer auto` se pasa solo a llama.cpp. **No medido contra el motor externo** (no se puede ejecutar aquí). El adivino
de terceros (RouterLookahead v2) es el que traía la 2.9; el de la 3.0 le suma el afinado, la atención anterior y las pistas
aprendidas: en el mismo banco pasa del 81 % al 95,5 % con `--adivino-extra 4`.

**Ajustes desde PowerShell (o cualquier terminal):** `cece-local-ai-run config` (o el alias corto `cece config`).

```powershell
cece config                        # ver todos los ajustes y sus valores
cece config contexto 16384         # desde ahora, todas las órdenes usan 16384
cece config motor mixto            # llama.cpp lee y el propio escribe
cece config adivino-extra 6
cece config pensar alto
cece config plugins no
cece config modelo qwen3.6-35b-a3b # el modelo por defecto (igual que «usar»)
cece config quitar contexto        # vuelve a lo normal
cece config reiniciar              # todo como de fábrica
cece-local-ai-run completar powershell | Out-String | Invoke-Expression   # Tab completa órdenes, ajustes y valores
```

Se guarda en `UserAndChats\config.json`. Lo que escribas en cada orden manda sobre lo guardado (`--contexto 4096`, o
`--adivino si` para los ajustes de sí/no). Claves: motor, leer, precision, contexto, pensar, entrada, salida, temp, max, hilos, sistema, adivino,
adivino-extra, expertos-gpu, expertos-ram, ram-expertos, vram, gpu, cpu, backend, kv, especulativa, borrador, lote,
carga, plugins, memoria, perfil, revisar, color, equipo. En bash/zsh: `source <(cece-local-ai-run completar bash)`.

**Actualizar todo:** volver a lanzar el instalador (o `cece-local-ai-run actualizar programa`) trae el código nuevo,
pone al día las herramientas y recompila:

| Sistema | Qué pone al día |
| --- | --- |
| Windows | Git, CMake, Vulkan SDK y Visual Studio Build Tools con `winget upgrade` (si los reconoce winget; si no hay versión nueva, lo dice y sigue); Git y CMake portátiles cuando el instalador trae una versión nueva |
| Linux | git, curl, CMake, el compilador y Vulkan con apt, dnf, zypper o apk (solo los que ya estén; en Arch, dice que uses `pacman -Syu`) |
| macOS | git y CMake con Homebrew, si los instaló Homebrew |
| Todos | el código (`git pull` si es una copia sin cambios tuyos; si el instalador cambió, sigue con el nuevo) |

llama.cpp se queda en b12931 a propósito: el motor mixto lee el formato de su memoria. En Windows, `actualizar
programa` abre otra ventana y cierra el programa para poder reemplazarlo. `CECE_SIN_ACTUALIZAR=1` lo desactiva (en CI
tampoco se actualiza).

## 🧠 Motor propio (2.0, ampliado en 2.1)

`--motor auto` (lo normal) usa el motor propio si sabe ejecutar el modelo y llama.cpp si no; y si el propio no puede
cargarlo (un tokenizador o una variante que aún no sabe), pasa solo a llama.cpp: **cualquier GGUF funciona**.
`--motor cece` o `--motor llama` lo fuerzan.

**Modelos que sabe ejecutar:** Qwen2 / 2.5 / 3 (normales), Qwen3 MoE, Qwen3.5 / 3.6 / 3.8 (híbridos: atención con
puerta + Gated DeltaNet, MoE con experto compartido), **Qwen3-Next**, DeepSeek V2 / V3 / V3.1 / R1 y Kimi K2.x (MLA +
MoE con sesgo de selección y grupos de expertos), **Llama 1/2/3.x, Mistral y Mixtral** (y casi todos sus derivados, que
usan la arquitectura `llama`) y **Mistral 3** (Mistral Small/Large 3, Ministral 3, con temperatura de atención).
Formatos de peso: F32, F16, BF16, Q4_0, Q4_1, Q5_0, Q5_1, Q8_0, Q2_K…Q6_K, IQ1…IQ4, TQ1/TQ2 y MXFP4 en la CPU; en la
gráfica **F32, F16, BF16, Q4_0, Q4_1, Q5_0, Q5_1, Q8_0, Q2_K, Q3_K, Q4_K, Q5_K, Q6_K, IQ4_NL, IQ4_XS y MXFP4** (los
IQ1/IQ2/IQ3 van a la CPU).

**Cómo trabaja la cocina** (con la idea de adivinar):

| Rol | Pieza | Qué hace |
| --- | --- | --- |
| 🥫 Despensa | SSD | Cada experto se lee **suelto** del GGUF (sus filas de gate/up/down están seguidas) |
| 🧑‍🍳 Ayudante | RAM | Caché de expertos con un tamaño fijo (`--ram-expertos GB`); saca el que lleva más tiempo sin usarse |
| 🏃 Pasaplatos | CPU | Hilos que traen del SSD a la RAM: primero los que hacen falta ya, luego los adivinados. El procesador copia los de la RAM a la gráfica |
| 👨‍🍳 Cocinero | GPU | Pesos densos en la VRAM y huecos para expertos; calcula con Vulkan (NVIDIA, AMD, Intel) |
| 🔮 Adivino | — | **RouterLookahead v2**: con el residuo tras la atención más el experto compartido, normalizado con la ganancia de la capa objetivo, prueba el enrutador de las capas **L+1 y L+2** y pide esos expertos por adelantado (L+2 solo los que tienen confianza) |

Código de terceros con licencia MIT (en `nucleo/src/cocina/adivino/`; créditos en `nucleo/AVISOS.md`) y sus ideas:

- **RouterLookahead v2** (`router_lookahead_v2.hpp`): el adivino de arriba, en **su propio hilo** con un buzón
  (`LatestLookaheadMailbox`: nunca bloquea y siempre trabaja con lo más nuevo). En el MoE de 1 GB adivina el
  76 % de los expertos elegidos sin margen (antes 71 %) y el 86 % con `--adivino-extra 4` (antes 84,5 %).
- **Devolver la caché de archivos** (`page_cache_drop.hpp`): si los expertos no caben en la RAM, cada experto leído se
  devuelve de la caché del sistema (ya está en la del ayudante), para no tenerlo dos veces.
- **Reparto en tres**: los expertos que están en la VRAM los calcula la GPU; los demás, la CPU **a la vez** (en otro
  hilo). Solo se suben a la VRAM unos pocos por token, y solo si están más "calientes" que el que sale (con poca VRAM,
  2-8 por token, según las reglas de poca VRAM). `CECE_SUBIDAS_POR_TOKEN` lo cambia.
- **Perfil de expertos** (#477): cuenta cuánto se usa cada experto, lo guarda al salir y, la próxima
  vez que abres el modelo, los más usados empiezan a subir a la RAM desde el principio. `--sin-perfil` lo apaga.

La cocina solo se pone en marcha cuando hace falta: si hay gráfica (los huecos de la VRAM se llenan desde la RAM) o
si los expertos no caben holgados en la RAM. Si caben, se leen directamente del archivo, que es más rápido.
`--ram-expertos GB` la activa siempre.

**Reparto de expertos entre RAM y gráfica** (modelos MoE, motor propio): todos los expertos se llevan a la RAM y a la
VRAM, por partes iguales por defecto. `--expertos-gpu N` pone N expertos por capa en la gráfica y el resto en la RAM;
`--expertos-ram N` hace lo contrario. También valen `--ram-expertos GB` / `--vram GB` si prefieres indicar gigas. Ejemplo: `cece-local-ai-run chat gpt-oss-120b --expertos-gpu 40`.

`/cocina` en el chat enseña cuántos expertos ya estaban en la RAM y en la VRAM, cuántos calculó la CPU a la vez, cuánto
se leyó del SSD y cuánto acierta el adivino.

**Varias gráficas.** Por defecto usa todas las dedicadas a la vez (si no hay ninguna, la integrada): las capas se
reparten según la VRAM libre de cada una, y los expertos van a la que más tiene. `--gpu 0,1` elige cuáles,
`--gpu todas` incluye también las integradas y `--cpu` no usa ninguna.

**Gráficas y controladores.** Al arrancar mira qué gráficas tiene el equipo y si Vulkan las ve con un controlador
reciente. Si falta algo te dice qué controlador se recomienda para IA y **pregunta antes** de instalarlo (por defecto
no): Intel con `winget` (Intel Driver & Support Assistant); NVIDIA y AMD en Windows abren su página oficial (la NVIDIA
App y AMD Adrenalin no están en winget); en Linux, `ubuntu-drivers` para NVIDIA y Mesa (RADV/ANV) para AMD e Intel.
`cece-local-ai-run graficas` lo revisa cuando quieras; `--sin-revisar` lo salta.

**Comprobado contra llama.cpp** con el mismo GGUF:

- logits de las 10 arquitecturas (qwen2, qwen3, qwen3moe, qwen35, qwen35moe, qwen3next, deepseek2, llama, llama
  MoE/Mixtral y mistral3) con modelos aleatorios de llama.cpp: diferencia máxima ~1e-7, por lotes y token a token, en
  la CPU y en la gráfica;
- los 16 formatos de la gráfica, tensor por tensor contra la CPU: ~1e-6;
- el reparto en tres con poca VRAM (2 huecos para 4 expertos): los mismos tokens que solo con la CPU;
- Q4_0, Q4_K_M, Q5_K_M, Q6_K, Q8_0 e IQ4_XS: ~1e-7 (usa los mismos kernels de ggml, copiados);
- tokenizador BPE y **SentencePiece** (Llama 1/2, Mistral 7B, Mixtral): idéntico en los 188 casos de prueba de
  llama.cpp (Qwen2, Qwen3.5, Llama-BPE y Llama-SPM), también al volver a texto;
- plantilla de chat (el Jinja del propio modelo; si no admite el rol "system", se junta con el primer mensaje como
  hace llama.cpp) y 32 tokens generados: idénticos, también con un Mixtral de prueba con vocabulario SentencePiece y
  plantilla `[INST]`;
- velocidad en un MoE de 1 GB con 2 núcleos: genera a 36 tok/s (llama.cpp: 30,6-37); lee el prompt a ~195-226 tok/s
  desde la 2.2 (llama.cpp: 210-231; ver abajo). Con la cocina forzada a 300 MB para 768 MB de expertos, 28,8 tok/s.

**Aún no:** DeepSeek V3.2 / V4 / V4.1, Kimi Linear / K3 / K3.1, Qwen4-exp, Gemma y Phi (van por llama.cpp) y
la cabeza MTP con el motor propio (los n-gramas sí, desde la 2.4).

## 🪨 Leer el prompt rápido (2.2)

Pensado para un PC de unos 700 € (por ejemplo una RTX 5060 de 8 GB, 16 GB de DDR5 y un Ryzen 7) con un modelo MoE
grande: los expertos que no caben en la VRAM viven en la RAM (y si tampoco caben, en el SSD), como en los motores de lectura rápida. La 2.2 se centra en la **lectura del prompt** (lo que tarda antes de
empezar a contestar):

| Qué | De dónde | Qué cambia |
| --- | --- | --- |
| Núcleos de 8 filas x 4 tokens (Q4_K, Q4_0, IQ4_NL, MXFP4) | "repack" de ggml, copiado | Cada trozo de pesos se descomprime una vez para 4 tokens. Las filas se reordenan al vuelo, así **no hace falta otra copia del modelo en la RAM** (ggml la hace) |
| tinyBLAS (Q8_0, Q5_0, Q4_0, IQ4_NL, F16, F32) | llamafile, copiado | Bloques de filas x tokens en registros, para los formatos que no tienen núcleo de 8x4 |
| Atención por grupos | propio | Las cabezas que comparten K/V (GQA) y 4 tokens leen cada fila de la caché una sola vez; exp y softmax con AVX2 (de ggml) |
| Matmul por bloques en la gráfica (`matmul.comp`) | propio | Con 16 tokens o más, cada grupo descomprime 32 filas una vez y las usa con 32 tokens (antes, otra vez cada 8 tokens). Los 16 formatos |
| Reparto CPU/gráfica de los expertos | `prefill::cpu_take`, de terceros | Al leer el prompt, de los expertos que están en la RAM y no en la VRAM, la CPU se queda los de menos tokens (hasta 8) mientras la gráfica sube y calcula el resto; cuántos, sale de que terminen a la vez (velocidad del bus medida al arrancar, precios del reparto). Solo con gráfica dedicada; `CECE_REPARTO_PROMPT=1/0` lo fuerza |
| Trozos del prompt | `prefill::chunk_plan`, de terceros | Trozos iguales en la rejilla de 256 tokens. Si los expertos vienen del SSD, trozos de hasta 2048 (cada trozo vuelve a traer casi todos los expertos, así se traen menos veces). `--lote N` lo fija |
| Cuantizar la entrada (Q8_K) con AVX2 | propio | Los mismos bytes que la versión de referencia de ggml, más rápido (también al escribir) |

Las partes con AVX2 se compilan aparte y se eligen al arrancar: el programa sigue funcionando en cualquier x86-64 (y
en ARM con los kernels genéricos).

**Medido** (MoE de 1 GB, Q4_K_M, 2 núcleos, solo CPU; `bench --prompt 512`):

| | Lee el prompt | Escribe |
| --- | --- | --- |
| motor propio 2.1 | ~126 tok/s (88-97 con 512 tokens en `nucleo-prueba`) | 35 tok/s |
| **motor propio 2.2** | **~195-226 tok/s** | **36 tok/s** |
| llama.cpp b12931 | 210-231 tok/s | 29-31 tok/s |

Los resultados siguen siendo los de llama.cpp: logits de las 10 arquitecturas a ~1e-7 en lote y token a token, en la
CPU y en la gráfica. La única diferencia: en un modelo denso Q4_K_M de prueba, un token sale a 1,5e-3 porque el núcleo
de 8x4 suma en otro orden y un valor cae justo en el límite de redondeo de la siguiente cuantización (llama.cpp tiene
el mismo efecto entre sus núcleos); el token elegido es el mismo.

**Sin medir aquí:** la gráfica de verdad. En esta máquina solo hay Vulkan por software (llvmpipe), donde los shaders
dan los mismos números pero no se puede medir la velocidad ni el reparto (por eso el reparto está apagado con
gráficas integradas o por software). El reparto original usa CUDA y solo funciona con NVIDIA Blackwell; aquí se copió su forma de
repartir y trocear, y el cálculo va con Vulkan (NVIDIA, AMD e Intel).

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

## 🔌 Plugins para las IAs, en cualquier lenguaje (2.9)

La IA puede usar herramientas durante el chat, con cualquier motor, y **siempre te pregunta antes** de ejecutar una
(`s` / `N` / `t` = sí a todas en esta sesión). Se guardan en `<datos>/plugins/<nombre>/` (en Windows
`%LOCALAPPDATA%\cece-local-ai\plugins`).

**Preinstalados.** Van dentro del programa y se instalan solos la primera vez que lo abres. Si cambias o borras uno, se
respeta; `plugins restaurar` los deja como de serie. La mayoría funcionan sin instalar nada (PowerShell en Windows, sh en
Linux/macOS):

| Plugin | Herramientas | Lenguajes |
| --- | --- | --- |
| hora | `hora_actual` | PowerShell (Windows) · sh (Linux/macOS) |
| sistema | `sistema_info`: sistema, CPU, RAM libre y disco | PowerShell · sh |
| notas | `nota_guardar`, `notas_leer` (en `UserAndChats/notas.txt`) | PowerShell · sh |
| calcular | `calcular`: cuentas exactas, sin ejecutar nada más | el primero que haya: JavaScript, Python, PowerShell o awk |
| web | `web_leer`; `web_resumen` es una **cadena**: baja la página y luego la recorta | Python o PowerShell → PowerShell o sh |
| chrome | IA en Chrome: abrir, leer, clic, escribir (perfil aparte, sin tus sesiones) | Python |

**Cualquier lenguaje, y varios a la vez.** El lenguaje se elige por la extensión del archivo (py, js, ts, ps1, sh, bat,
rb, php, pl, lua, go, java, r, jl, swift, dart, exe…), y los compilados (Rust, C, C++…) se compilan solos la primera vez.
Una herramienta puede encadenar lenguajes: el primer paso recibe los argumentos en JSON y cada paso recibe lo que
escribió el anterior.

```json
{"nombre": "web", "descripcion": "...",
 "herramientas": [
  {"nombre": "web_leer", "descripcion": "Devuelve el texto de una página", "parametros": {"url": "dirección"},
   "archivo": ["web.py", "web.ps1"]},
  {"nombre": "web_resumen", "descripcion": "...", "parametros": {"url": "dirección", "palabras": "cuántas"},
   "pasos": [{"archivo": ["web.py", "web.ps1"]},
             {"archivo_windows": "recortar.ps1", "archivo_unix": "recortar.sh"}]}]}
```

| Campo | Qué hace |
| --- | --- |
| `archivo` | El archivo que se ejecuta; una lista usa el primero cuyo lenguaje esté instalado |
| `comando` | Una orden completa (para cualquier otro lenguaje o programa) |
| `argumentos` | Se añade detrás del archivo o del comando |
| `compilar` + `crea` | Para lenguajes compilados: se compila la primera vez |
| `_windows`, `_unix`, `_linux`, `_mac` | Variante de cualquier campo para ese sistema |
| `pasos` | Lista de pasos (cada uno con los campos de arriba), en cadena |

Entrada y salida en UTF-8; lo que escribe el último paso es lo que lee la IA (hasta 6000 letras). Los errores van aparte
y solo se enseñan si un paso falla. Todos los pasos tienen `CECE_ARGS` (los argumentos en JSON), `CECE_PASO`,
`CECE_PASOS`, `CECE_PLUGIN`, `CECE_DATOS` y `CECE_CARPETA_USUARIO`. Si a una herramienta le falta su lenguaje, no se le
ofrece a la IA y `plugins` dice qué instalar.

**Dónde crearlos:**

- En la web: **[Creador de plugins](https://cece131015-ctrl.github.io/cece-local-ai-run/plugins.html)** (sin internet:
  `herramientas/creador-plugins.html`). Eliges lenguajes y parámetros y descargas el `.zip` listo para descomprimir en
  la carpeta de plugins.
- En la terminal:

```
cece-local-ai-run plugins                                  los que hay, y qué falta para los que no se pueden usar
cece-local-ai-run plugins lenguajes                        qué lenguajes tienes instalados
cece-local-ai-run plugins nuevo traductor                  uno nuevo con el primer lenguaje que tengas
cece-local-ai-run plugins nuevo mezcla --lenguajes python,javascript,rust   una cadena de tres lenguajes
cece-local-ai-run plugins probar mezcla texto=hola         ejecutarlo sin la IA (también '{"texto":"hola"}')
cece-local-ai-run plugins carpeta | restaurar
```

Las plantillas están en `plantillas/` (las mismas para la web y para el programa; tras cambiarlas,
`python3 scripts/generar_creador_plugins.py` actualiza la página).

**Probado aquí** (Linux): los plugins de serie; cadenas de hasta 12 lenguajes (Python, JavaScript, Ruby, Go, Bash, Rust,
C, C++, Java, PHP, Perl, TypeScript); las alternativas (sin Node usa Python, sin Python usa awk); compilar la primera vez;
un plugin hecho en la web, descargado e instalado; respetar tus cambios y actualizar los que no has tocado. En las pruebas
automáticas, además: Windows con PowerShell 5.1, CMD y Git Bash (cadena de 14 lenguajes) y macOS. **No probado:** Lua.

## ⚡ Escribir y pensar más deprisa (2.4)

Escribir es leer los pesos activos del modelo una vez por token, así que **tok/s ≈ ancho de banda de memoria ÷ MB
activos por token**. Eso marca el techo, y es lo que decide si 300 tok/s es posible en un equipo:

| Equipo (ejemplo) | Ancho de banda | Modelo | MB activos/token | Techo aproximado |
| --- | --- | --- | --- | --- |
| Este banco (2 núcleos) | 26 GB/s | MoE 1,6B (0,5B activos) | 344 | ~75 tok/s (hoy ~37) |
| PC de ~700 €, solo RAM DDR5 | ~60 GB/s | MoE 30B (3B activos, Q4) | ~1 700 | ~35 tok/s |
| PC de ~700 € con gráfica de ~450 GB/s | ~450 GB/s | MoE con 3B activos en la gráfica | ~1 700 | ~260 tok/s |

Cambios de la 2.4:

- **Escritura especulativa con el motor propio (n-gramas, sin modelo extra).** Se busca en lo ya escrito (prompt y
  respuesta) cómo siguió la última vez la misma frase y se comprueban esos tokens de golpe, leyendo los pesos una vez.
  Con las mismas probabilidades de siempre: solo se aceptan tokens que el modelo habría elegido. Si falla, deja de
  intentarlo un rato (cada vez más largo), así que cuesta poco cuando no acierta. Se apaga con `--sin-especulativa`;
  `--borrador N` cambia los tokens por comprobación (6 por defecto). Desde la 3.7 también con capas recurrentes.
- **Muestreo sin ordenar todo el vocabulario** (los k mejores de una pasada, en vez de ordenar 150 000 logits por token).

**Medido aquí** (banco MoE de 1 GB, 2 núcleos, solo CPU, tandas intercaladas; esta máquina varía hasta ±20 %):

| | cece 2.4 | llama.cpp |
| --- | --- | --- |
| Escribir, token a token | 37-40 tok/s | 35-37 tok/s (empate) |
| Escribir, con texto repetitivo (n-gramas) | ~54 tok/s | - |
| Leer prompt de 128 tokens | 224-242 tok/s | 260-270 tok/s (llama.cpp algo más rápido) |

La corrección se comprobó así: con los kernels en coma flotante la salida es idéntica con y sin especulativa en
Qwen2, Qwen3, Qwen3 MoE y DeepSeek. Con los kernels cuantizados (los normales) el lote y el token a token difieren en el
redondeo, como en llama.cpp, y en un modelo de prueba con pesos al azar eso cambia algún token.

**No medido:** el efecto en texto real (los modelos de prueba son pesos al azar: aciertan o fallan por casualidad), ni
en una gráfica real. **Pendiente:** kernels AVX-512/VNNI (esta CPU los tiene, el motor propio usa AVX2) y 300 tok/s
no se alcanzan en esta máquina: hace falta ancho de banda (gráfica) o menos MB activos por token.

## 🧠 Memoria (2.3)

Los modelos ahora tienen dos memorias, y funcionan con los dos motores:

| Memoria | Qué guarda | Cómo se usa |
| --- | --- | --- |
| **De la conversación** (contexto) | Lo que el modelo ya leyó de cada chat (caché K/V y estado recurrente) | Al continuar el chat (`--continuar`, `/abrir`) no se vuelve a leer: se ve como «⚡ Contexto recuperado». Se guardan los 4 últimos chats |
| **A largo plazo** | Lo que le pides recordar, común a todos los modelos y chats | Se añade a las instrucciones de sistema |

En el chat:

- `/recordar TEXTO` · `/memoria` (ver la lista) · `/olvidar N`, `/olvidar TEXTO` o `/olvidar todo`
- En lenguaje natural: «recuerda que vivo en Madrid», «olvida que…». Se apunta y el mensaje llega al modelo.
- `--sin-memoria` la apaga en esa sesión. Se guarda en `UserAndChats/memoria.json` (como mucho 60 datos de 400 letras, para no
  gastar el contexto; si se pasa, se olvida lo más antiguo).

**Comprobado** (modelos de prueba pequeños, solo CPU): con el contexto recuperado la respuesta sale idéntica a releer
la conversación entera en Qwen3 MoE, Qwen3.5 (capas recurrentes), Qwen3.5 MoE y DeepSeek (MLA); un archivo de contexto
cortado o de otro modelo se ignora y se relee. Si cambias la memoria a largo plazo, el principio del prompt cambia y esa
vez se relee el chat (después vuelve a reutilizarse). Un contexto guardado ocupa lo que el K/V del modelo con los tokens
usados (cientos de MB en chats largos).

## Leer, pensar y escribir más rápido (1.3)

**Leer**
- **Continuar un chat sin releerlo.** Al salir (`/salir`, Ctrl+C, `/nuevo`, `/abrir`) se guarda el contexto del modelo
  (KV y estado) en `contexto/`. Con `chat --continuar` o `/abrir` se recupera y solo se lee lo nuevo. Un chat de 1.950
  tokens tardó **2,6 s** en continuar en vez de **12,7 s** (CPU de 2 núcleos). Se guardan los de los 4 últimos chats y
  no sirven si cambia el modelo o el contexto.
- **Contexto lleno sin releerlo todo en cada turno.** Antes, con el contexto lleno, cada mensaje cambiaba el principio
  del chat y había que leerlo entero otra vez. Ahora, cuando toca olvidar, olvida hasta dejar el 60 % libre y sigue
  dejando fuera lo mismo: se relee una vez cada varios turnos. En la prueba, de leer todo el chat en cada turno pasó a
  leer 100 tokens una vez cada 4 turnos.
- **Lotes de 2.048 tokens para leer el prompt** cuando los expertos están en la RAM y hay GPU (si el cálculo extra no
  quita más del 30 % de la caché de expertos). La caché de expertos solo actúa con lotes de hasta 32 tokens; con más,
  llama.cpp sube los expertos a la GPU en cada pasada, y con lotes 4 veces más grandes lo hace 4 veces menos.
  `--lote N` para elegirlo tú.
- **Carga con E/S directa** de los modelos que ocupan más de media RAM: no pasan por la caché de disco del sistema
  (que los duplicaría en la RAM). `--carga dio` para forzarlo.

**Pensar**
- **Niveles de razonamiento** (`--pensar NIVEL`, `/pensar NIVEL` en el chat o `cece config pensar NIVEL`). Cada
  nivel son los tokens que puede pensar como mucho; al llegar, el motor cierra el `<think>` con una frase y el modelo
  responde.

  | Nivel | Tokens de razonamiento | Contexto con el que abre el chat |
  | --- | --- | --- |
  | `bajo` | 1.024 | 8.192 |
  | `medio` | 4.096 | 8.192 |
  | `alto` (por defecto) | 12.000 | 18.432 |
  | `extra` | 20.000 | 26.624 |
  | `max` | 56.000 | 62.464 |
  | un número | esos tokens | los tokens + 6.144 |
  | `personalizado` | eliges la entrada y la salida | entrada + salida |
  | `xmax` | sin límite y repasa (ver abajo) | 32.768 |
  | `no` | responde directamente | el normal |

  - **personalizado:** `--pensar personalizado --entrada 8000 --salida 16000`, o solo `--entrada` y `--salida`, o
    `/pensar personalizado 8000 16000` en el chat. La entrada son los tokens para leer (prompt e historial): si el chat
    crece, se olvidan los mensajes más antiguos. La salida son los tokens que escribe cada respuesta (razonar y
    responder): de ella, una cuarta parte (entre 256 y 4.096) se guarda para la respuesta y el resto es para pensar.
  - **El contexto se ajusta solo** al nivel si no pides `--contexto`, sin pasar de lo que admite el modelo ni del
    40 % de la RAM libre para su memoria (la del motor propio va en float y ocupa más). Si no llega, el chat lo dice y
    el modelo piensa hasta donde quepa; un personalizado que no cabe se reduce en proporción.
  - El nivel también se pasa a la plantilla (`reasoning_effort`: low hasta 1.024, medium hasta 4.096, high a partir de
    ahí) para los modelos que lo entienden.
- **xmax** (`--pensar xmax` o `/pensar xmax`): sin límite de tokens y **pensando más** de lo que el modelo pensaría
  solo:
  - cuando el modelo intenta cerrar el razonamiento (`</think>`), el motor cambia ese cierre por
    *"Wait, let me think about this more carefully and double-check my reasoning."* y el modelo repasa lo pensado
    (hasta 2 veces). Es el *budget forcing* del trabajo s1, que mejora las respuestas difíciles;
  - pide a la plantilla el esfuerzo máximo (`reasoning_effort: high`) y añade al mensaje de sistema que razone paso a
    paso, pruebe varios enfoques y compruebe la respuesta;
  - abre el chat con 32.768 tokens de contexto (si la memoria da; si no, menos) y deja la mitad libre para pensar.

  Tarda más en responder: es para preguntas difíciles. Los repasos funcionan con los modelos cuyo cierre del
  razonamiento es un solo token (Qwen3 y siguientes, DeepSeek…); en los demás, xmax es sin límite + esfuerzo máximo.

**Escribir**
- **La cabeza MTP adivina más cuando está segura:** borradores de hasta 6 tokens (3 en modelos con memoria recurrente),
  y deja de adivinar cuando su confianza baja del 60 % (75 % con los expertos en la RAM, donde comprobar tokens de más
  cuesta más).

## Velocidad (1.2)

- **Decodificación especulativa.** El modelo adivina varios tokens y los comprueba todos en una sola pasada:
  - **cabeza MTP** de Qwen3.5/3.6/3.8, GLM, DeepSeek…, venga dentro del GGUF o aparte (`mtp-…gguf`, se descarga sola al
    instalar);
  - **n-gramas**: cuando la respuesta repite algo ya escrito (código que se reescribe, citas, el razonamiento que se
    repite en la respuesta) copia el trozo de golpe.

  Por defecto (`--especulativa auto`) **se mide en marcha** si compensa en tu equipo: alterna tandas con y sin borrador
  y se queda con la más rápida. Si la cabeza MTP acierta menos del 25 %, se descarga y libera su memoria. Con los
  expertos de un MoE en la RAM, comprobar varios tokens despierta más expertos, así que allí puede no compensar:
  el motor lo detecta solo.
- **Modelos híbridos (Qwen3.5 y siguientes):** su memoria recurrente no se puede recortar, y antes se releía toda la
  conversación en cada turno. Ahora guarda un checkpoint al final de tu mensaje y solo lee lo nuevo.
- **~280 MB menos de VRAM** con vocabularios de 150k: llama.cpp reservaba sitio para 512 filas de logits que nunca se
  usan. Esa VRAM pasa a la caché de expertos.
- **Expertos en la RAM con GPU:** se leen a RAM fijada (*pinned*) en vez de mapearlos; así suben a la GPU más deprisa
  (lo que recomienda llama.cpp). Si el sistema no da esa memoria, vuelve a mapear.
- **Hilos:** para generar usa solo los núcleos rápidos (en Intel híbridos los núcleos E frenan a todos); para leer el
  prompt, todos. Un grupo de hilos fijo evita crear hilos en cada token (binarios sin OpenMP, como en macOS).
- **Solo CPU:** si sobra RAM, el KV va en 16 bits: el prompt se lee un 18 % más rápido.

Medido en una CPU de 2 núcleos con un MoE sintético de 1 GB (Q4_K_M, 64 expertos), `bench --rep 3`:

| | Lectura del prompt | Generación |
| --- | ---: | ---: |
| `llama-bench` (referencia) | 291 tok/s | 39–43 tok/s |
| cece 1.1 | 250 tok/s | 39–45 tok/s |
| cece 1.2 sin especulativa | 287–295 tok/s | 37–38 tok/s |
| cece 1.2 con n-gramas, texto que se repite | 288 tok/s | 82–95 tok/s |

En la CPU la generación ya iba a la par de llama.cpp (la limita la velocidad de la RAM). Lo que sube es la lectura del
prompt y, cuando el texto se repite, la generación. Con texto nuevo los n-gramas no ayudan y el control automático los
deja apagados. Las ganancias de la cabeza MTP y de la caché de expertos dependen de la GPU y del modelo, y no las he
podido medir aquí.

Con muestreo voraz, el texto con especulativa es el mismo salvo donde dos tokens casi empatan: evaluar varios tokens
en un lote cambia el último decimal (pasa igual en llama.cpp; lo comprobé con su ejemplo `speculative-simple`).

Opciones: `--especulativa auto|mtp|ngram|no` (o `--sin-especulativa`), `--borrador 3`, `--kv auto|q8|f16`,
`--carga auto|mmap|ram`, `--hilos N`. En el chat, `--verbose` enseña cuántos tokens del prompt se leen y cuántos se
reutilizan.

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
