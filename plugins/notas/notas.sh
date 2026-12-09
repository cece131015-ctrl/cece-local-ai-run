#!/bin/sh
# notas (sh): guardar | leer, en la carpeta del usuario (CECE_CARPETA_USUARIO)
accion="${1:-leer}"
entrada=$(cat)
carpeta="${CECE_CARPETA_USUARIO:-$HOME/.local/share/cece-local-ai/UserAndChats}"
mkdir -p "$carpeta"
archivo="$carpeta/notas.txt"
if [ "$accion" = "guardar" ]; then
  # el valor de "texto" del JSON (sin dependencias: sed); \" y \n se convierten
  # sed -E (ERE) funciona igual en Linux (GNU) y en macOS (BSD); «\|» en BRE solo existe en GNU
  texto=$(printf '%s' "$entrada" | sed -nE 's/.*"texto"[[:space:]]*:[[:space:]]*"(([^"\\]|\\.)*)".*/\1/p' | sed 's/\\n/ /g; s/\\"/"/g; s/\\\\/\\/g')
  if [ -z "$texto" ]; then echo "error: falta «texto»"; exit 0; fi
  printf '%s  %s\n' "$(date '+%Y-%m-%d %H:%M')" "$texto" >> "$archivo"
  echo "Nota guardada."
else
  if [ -f "$archivo" ]; then tail -n 50 "$archivo"; else echo "(todavía no hay notas)"; fi
fi
