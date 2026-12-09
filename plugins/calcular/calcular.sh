#!/bin/sh
# calcular (awk): solo números y operadores, nada más llega a awk
entrada=$(cat)
x=$(printf '%s' "$entrada" | sed -n 's/.*"expresion"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p')
[ -z "$x" ] && x="$entrada"
x=$(printf '%s' "$x" | tr ',' '.')
if [ -z "$(printf '%s' "$x" | tr -d '[:space:]')" ] || printf '%s' "$x" | grep -q '[^0-9+*/%^(). -]'; then
  echo "error: solo números y + - * / % ^ ( )"; exit 0
fi
awk "BEGIN { r = ($x); print r }" 2>/dev/null || echo "error: expresión mal escrita"
