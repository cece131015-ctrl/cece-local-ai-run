#!/usr/bin/env bash
# Instalador de cece-local-ai-run para Linux y macOS, en una línea:
#
#   curl -fsSL https://raw.githubusercontent.com/cece131015-ctrl/cece-local-ai-run/main/instalar-web.sh | bash
#
# Descarga el código (o lo pone al día) y lo compila con instalar.sh, que instala lo que falte y pone al día lo que ya
# estaba (git, curl, CMake, el compilador, Vulkan).  Volver a lanzarlo actualiza todo.  También:
#   cece-local-ai-run actualizar programa
# Opciones por variable de entorno:  CECE_BACKENDS=cuda,vulkan   CECE_RAMA=main   CECE_NATIVO=1   CECE_SIN_ACTUALIZAR=1
set -euo pipefail
repo="https://github.com/cece131015-ctrl/cece-local-ai-run.git"
rama="${CECE_RAMA:-main}"
src="${HOME}/.local/share/cece-local-ai/src"
tengo() { command -v "$1" >/dev/null 2>&1; }
SUDO=""
[[ "$(id -u)" -ne 0 ]] && SUDO="sudo"

echo "cece-local-ai-run · instalador"
# Git hace falta para bajar el código (lo demás lo instala instalar.sh).
if ! tengo git; then
  if [[ "$(uname)" == "Darwin" ]]; then
    echo "⬇  Faltan las herramientas de línea de comandos de Xcode (traen git): se abre su instalador. Acéptalo y espera…"
    xcode-select --install >/dev/null 2>&1 || true
    for _ in $(seq 1 720); do tengo git && xcode-select -p >/dev/null 2>&1 && break; sleep 5; done
  else
    echo "⬇  Falta git: lo instalo (puede pedir tu contraseña)…"
    if tengo apt-get; then $SUDO apt-get update -qq || true; $SUDO apt-get install -y git
    elif tengo dnf; then $SUDO dnf install -y git
    elif tengo pacman; then $SUDO pacman -S --needed --noconfirm git
    elif tengo zypper; then $SUDO zypper --non-interactive install git
    elif tengo apk; then $SUDO apk add git
    fi
  fi
fi
tengo git || { echo "✗ Falta git. Instálalo (brew install git / sudo apt install git) y vuelve a lanzar esto."; exit 1; }

mkdir -p "$(dirname "$src")"
if [[ -d "$src" && ! -d "$src/.git" ]]; then rm -rf "$src"; fi   # descarga a medias de otra vez
if [[ -d "$src/.git" ]]; then
  echo "⬇  Actualizando el código…"
  git -C "$src" fetch --depth 1 origin "$rama"
  git -C "$src" checkout -q -f FETCH_HEAD
else
  echo "⬇  Descargando el código…"
  git clone --depth 1 --branch "$rama" "$repo" "$src"
fi

args=()
[[ -n "${CECE_BACKENDS:-}" ]] && args+=("$CECE_BACKENDS")
[[ -n "${CECE_NATIVO:-}" ]] && args+=(--nativo)
export CECE_CODIGO_AL_DIA=1   # el código ya está al día: instalar.sh solo pone al día las herramientas
echo "Compilando (puede tardar bastantes minutos)…"
exec bash "$src/instalar.sh" ${args[@]+"${args[@]}"}
