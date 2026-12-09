#!/bin/sh
# recortar (sh): segundo paso de web_resumen; recibe el texto del paso anterior
texto=$(cat)
case "$texto" in error:*) printf '%s\n' "$texto"; exit 0 ;; esac
n=$(printf '%s' "${CECE_ARGS:-}" | sed -n 's/.*"palabras"[[:space:]]*:[[:space:]]*"\{0,1\}\([0-9][0-9]*\).*/\1/p')
[ -z "$n" ] && n=120
printf '%s\n' "$texto" | awk -v n="$n" '{ for (i = 1; i <= NF; i++) w[++c] = $i }
  END { m = (c < n ? c : n); printf "(%d palabras; estas son las primeras %d)\n", c, m; for (i = 1; i <= m; i++) printf "%s%s", w[i], (i < m ? " " : "\n") }'
