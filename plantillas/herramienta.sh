#!/usr/bin/env bash
# {{NOMBRE}} · {{HERRAMIENTA}} (Bash: Linux, macOS o Git Bash en Windows) - plugin de cece-local-ai-run
# Entrada (stdin): JSON con los argumentos; en una cadena de pasos, la salida del paso anterior.  Salida: stdout.
entrada="$(cat)"
texto="$(printf '%s' "$entrada" | sed -n 's/.*"texto"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p')"
[ -z "$texto" ] && texto="$entrada"
printf 'Bash recibió: %s\n' "$texto"
