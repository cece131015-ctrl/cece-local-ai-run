# 🔌 Plugins for the AIs, in any language

The AI can use tools during the chat, with any engine, and **always asks you first** before running one
(`y` / `N` / `t` = yes to all in this session). They live in `<data>/plugins/<name>/` (on Windows
`%LOCALAPPDATA%\cece-local-ai\plugins`).

**Built in.** They ship inside the program and install themselves the first time you open it. If you change or delete
one, that's respected; `plugins restaurar` puts them back as shipped. Most work without installing anything
(PowerShell on Windows, sh on Linux/macOS):

| Plugin | Tools | Languages |
| --- | --- | --- |
| hora | `hora_actual` | PowerShell (Windows) · sh (Linux/macOS) |
| sistema | `sistema_info`: system, CPU, free RAM and disk | PowerShell · sh |
| notas | `nota_guardar`, `notas_leer` (in `UserAndChats/notas.txt`) | PowerShell · sh |
| calcular | `calcular`: exact math, runs nothing else | the first one available: JavaScript, Python, PowerShell or awk |
| web | `web_leer`; `web_resumen` is a **chain**: downloads the page, then trims it | Python or PowerShell → PowerShell or sh |
| chrome | AI in Chrome: open, read, click, type (separate profile, none of your sessions) | Python |

**Any language, several at once.** The language comes from the file extension (py, js, ts, ps1, sh, bat, rb, php, pl,
lua, go, java, r, jl, swift, dart, exe…), and compiled ones (Rust, C, C++…) are built the first time. A tool can chain
languages: the first step gets the arguments as JSON and each step gets what the previous one wrote.

```json
{"nombre": "web", "descripcion": "...",
 "herramientas": [
  {"nombre": "web_leer", "descripcion": "Returns the text of a page", "parametros": {"url": "address"},
   "archivo": ["web.py", "web.ps1"]},
  {"nombre": "web_resumen", "descripcion": "...", "parametros": {"url": "address", "palabras": "how many"},
   "pasos": [{"archivo": ["web.py", "web.ps1"]},
             {"archivo_windows": "recortar.ps1", "archivo_unix": "recortar.sh"}]}]}
```

| Field | What it does |
| --- | --- |
| `archivo` | The file to run; a list uses the first one whose language is installed |
| `comando` | A full command (for any other language or program) |
| `argumentos` | Added after the file or the command |
| `compilar` + `crea` | For compiled languages: built the first time |
| `_windows`, `_unix`, `_linux`, `_mac` | A per-system variant of any field |
| `pasos` | A list of steps (each with the fields above), chained |

Input and output are UTF-8; what the last step writes is what the AI reads (up to 6000 characters). Errors go apart and
only show if a step fails. Every step gets `CECE_ARGS` (the arguments as JSON), `CECE_PASO`, `CECE_PASOS`,
`CECE_PLUGIN`, `CECE_DATOS` and `CECE_CARPETA_USUARIO`. If a tool's language is missing, it isn't offered to the AI and
`plugins` says what to install.

**Where to make them:**

- On the web: **[Plugin maker](https://cece131015-ctrl.github.io/cece-local-ai-run/plugins.html)** (offline:
  `herramientas/creador-plugins.html`). Pick languages and parameters and download the `.zip`, ready to unzip into the
  plugins folder.
- In the terminal:

```
cece plugins                                   the ones there are, and what's missing for the ones that can't run
cece plugins lenguajes                         which languages you have installed
cece plugins new traductor                     a new one with the first language you have
cece plugins new mezcla --lenguajes python,javascript,rust   a chain of three languages
cece plugins test mezcla texto=hola            run it without the AI (also '{"texto":"hola"}')
cece plugins carpeta | restaurar
```

The templates are in `plantillas/` (the same for the web and the program; after changing them,
`python3 scripts/generar_creador_plugins.py` updates the page).

**On and off:** in the panel, Plugins, or `cece plugins off chrome`. What's off isn't offered to the AI, which then reads less.

**🐙 From GitHub, with just the address:** in the panel, Plugins → From GitHub, or:

```bash
cece plugins install https://github.com/affaan-m/ECC   # also owner/repo, or the address of a folder inside it
cece plugins skills                    what they bring  ·  cece plugins skills docker   search
cece plugins update [NAME]             bring them up to date
cece plugins allow NAME | off NAME | remove NAME
```

It understands the plugins and skills made for Claude Code, Codex and others (`skills/`, `agents/`, `commands/`, `.mcp.json`) and Cece's own
(`plugin.json`). The AI finds and reads the skill it needs by itself; to choose one, `/name what you want` in the chat.

- **Nothing of theirs runs when installing.** Their installers and hooks are never executed, and only the files Cece uses are kept.
- If one brings **programs** (tools or MCP servers), they stay off until you say yes: `cece plugins allow NAME`, or its button in the panel. After an
  update, Cece asks again.
- A skill is text written by someone else that the AI follows: install only from people you trust.
- They live in `<data>/plugins-github/`. Needs a Cece built with Rust (the ready-made one for Windows is).

**Made by others:** any MCP server that runs on this computer. In the panel, Plugins (a click for the known ones, or paste the JSON its page gives), or
`cece plugins add NAME COMMAND ARGUMENTS…`. They're kept in `UserAndChats/mcp.json`, in the usual format. They run with your permissions: add only the ones you
trust. The sessions of the panel use them, asking first unless you gave full access.

**In other programs:** `cece mcp` offers cece's own over the Model Context Protocol (stdio): add an MCP server with the command `cece` and the argument `mcp`.

**Tested** (automatic tests on Linux, Windows with PowerShell 5.1, CMD and Git Bash, and macOS): the built-in plugins;
chains of up to 14 languages; the fallbacks (no Node → Python, no Python → awk); building the first time; a plugin made on
the web, downloaded and installed; keeping your changes. **Not tested:** Lua.

Back to the [README](../README.md).
