#!/usr/bin/env python3
# {{NOMBRE}} · {{HERRAMIENTA}} (Python) - plugin de cece-local-ai-run
# Entrada (stdin): JSON con los argumentos que pide la IA; en una cadena de pasos, la salida del paso anterior.
# Salida (stdout): lo que escribas es lo que lee la IA.  También tienes CECE_ARGS (JSON), CECE_PLUGIN y CECE_DATOS.
import json, sys
for f in (sys.stdin, sys.stdout):
    try: f.reconfigure(encoding="utf-8")
    except Exception: pass
entrada = sys.stdin.read()
try:
    datos = json.loads(entrada)
except Exception:
    datos = {"texto": entrada}
texto = datos.get("texto", "") if isinstance(datos, dict) else str(datos)
print(f"Python recibió: {str(texto).strip()}")
