#!/usr/bin/env python3
"""Mete las plantillas de plantillas/ en la página del creador de plugins y saca las copias para usar sin internet.

    python3 scripts/generar_creador_plugins.py

- web/plugins.html: el bloque <script id="plantillas" type="application/json"> se rellena con plantillas/ (las mismas
  que lleva dentro el programa para «cece-local-ai-run plugins nuevo»), así la web y el programa crean lo mismo.
- herramientas/creador-plugins.html y herramientas/calculadora-tokens.html: copias de web/ con los enlaces cambiados.
"""
import json, pathlib, re, sys

raiz = pathlib.Path(__file__).resolve().parent.parent
plant = raiz / "plantillas"
datos = {"lenguajes": json.loads((plant / "lenguajes.json").read_text(encoding="utf-8")), "archivos": {}}
for f in sorted(plant.iterdir()):
    if f.is_file() and f.name != "lenguajes.json":
        texto = f.read_text(encoding="utf-8").replace("\r\n", "\n")
        if f.suffix.lower() in (".bat", ".cmd", ".ps1"):  # formato de Windows, como los deja git en Windows
            texto = texto.replace("\n", "\r\n")
        datos["archivos"][f.name] = texto
bloque = json.dumps(datos, ensure_ascii=False, indent=None).replace("</", "<\\/")

web = raiz / "web" / "plugins.html"
html = web.read_text(encoding="utf-8")
nuevo, n = re.subn(r'(<script id="plantillas" type="application/json">)(.*?)(</script>)',
                   lambda m: m.group(1) + "\n" + bloque + "\n" + m.group(3), html, flags=re.S)
if n != 1:
    sys.exit("no encuentro el bloque de plantillas en web/plugins.html")
web.write_text(nuevo, encoding="utf-8", newline="\n")

herr = raiz / "herramientas"
(herr / "creador-plugins.html").write_text(
    nuevo.replace('href="index.html"', 'href="calculadora-tokens.html"').replace('href="plugins.html"', 'href="creador-plugins.html"'),
    encoding="utf-8", newline="\n")
calc = (raiz / "web" / "index.html").read_text(encoding="utf-8")
(herr / "calculadora-tokens.html").write_text(
    calc.replace('href="index.html"', 'href="calculadora-tokens.html"').replace('href="plugins.html"', 'href="creador-plugins.html"'),
    encoding="utf-8", newline="\n")
print(f"✓ {len(datos['archivos'])} plantillas en web/plugins.html · copias en herramientas/")
