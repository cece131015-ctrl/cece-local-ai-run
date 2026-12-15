# 🔌 Plugins para las IAs, en cualquier lenguaje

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

Volver al [README](../README.md).
