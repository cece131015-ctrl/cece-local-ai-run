#!/usr/bin/env bash
# Compila e instala cece-local-ai-run en Linux y macOS, para cualquier gráfica.
#
#   ./instalar.sh                     detecta lo que hay: CUDA (NVIDIA), ROCm (AMD), Vulkan (NVIDIA, AMD, Intel), Metal (Mac)
#   ./instalar.sh cuda,vulkan         elige tú (cuda, vulkan, hip, sycl, metal, cpu)
#   ./instalar.sh --nativo            solo para este equipo (compila más rápido, no sirve en otros)
#
# En Linux el resultado es universal: un programa y una biblioteca por backend y por tipo de CPU, que se cargan al
# arrancar según el equipo.  Para otra versión de llama.cpp:  CECE_LLAMA_TAG=b13000 ./instalar.sh
set -euo pipefail
cd "$(dirname "$0")"

falta() { echo "✗ Falta $1. $2"; exit 1; }
pregunta() { read -r -p "$1 [S/n] " r || true; [[ -z "$r" || "$r" =~ ^[sSyY] ]]; }
tengo() { command -v "$1" >/dev/null 2>&1; }
SUDO=""
[[ "$(id -u)" -ne 0 ]] && SUDO="sudo"

# Instala paquetes del sistema con el gestor que haya (apt, dnf, pacman, zypper, apk).  Van uno a uno: si en esta
# distribución uno no existe, los demás se instalan igual.  Palabras clave: compilador, git, curl, cmake, vulkan.
sistema_instalar() {
  local gestor="" g w p cmd
  local paquetes=()
  if [[ -n "$SUDO" ]] && ! tengo sudo; then echo "  No tengo permisos de administrador (falta sudo)."; return 1; fi
  for g in apt-get dnf pacman zypper apk; do
    if tengo "$g"; then gestor="$g"; break; fi
  done
  [[ -n "$gestor" ]] || { echo "  No reconozco el gestor de paquetes de este sistema."; return 1; }
  for w in "$@"; do
    case "$gestor:$w" in
      apt-get:compilador)              paquetes+=(build-essential) ;;
      apt-get:vulkan)                  paquetes+=(libvulkan-dev glslc spirv-headers mesa-vulkan-drivers) ;;
      dnf:compilador|zypper:compilador) paquetes+=(gcc-c++ make) ;;
      dnf:vulkan)                      paquetes+=(vulkan-loader-devel glslc spirv-headers-devel mesa-vulkan-drivers) ;;
      zypper:vulkan)                   paquetes+=(vulkan-devel shaderc spirv-headers) ;;
      pacman:compilador)               paquetes+=(base-devel) ;;
      pacman:vulkan)                   paquetes+=(vulkan-headers vulkan-icd-loader shaderc spirv-headers) ;;
      apk:compilador)                  paquetes+=(build-base) ;;
      apk:vulkan)                      paquetes+=(vulkan-headers vulkan-loader-dev shaderc spirv-headers) ;;
      *)                               paquetes+=("$w") ;;
    esac
  done
  echo "⬇  Instalo con $gestor: ${paquetes[*]}"
  case "$gestor" in
    apt-get) $SUDO apt-get update || true; cmd="apt-get install -y" ;;
    dnf)     cmd="dnf install -y" ;;
    pacman)  cmd="pacman -S --needed --noconfirm" ;;
    zypper)  cmd="zypper --non-interactive install" ;;
    apk)     cmd="apk add" ;;
  esac
  for p in "${paquetes[@]}"; do
    # shellcheck disable=SC2086
    $SUDO $cmd "$p" || echo "  (no pude instalar $p)"
  done
  return 0
}

# Lo básico: compilador, make, git y curl.  Si falta algo se instala solo.
if [[ "$(uname)" == "Darwin" ]]; then
  if ! xcode-select -p >/dev/null 2>&1; then
    echo "⬇  Faltan las herramientas de línea de comandos de Xcode (compilador y git): se abre su instalador. Acéptalo y espera…"
    xcode-select --install >/dev/null 2>&1 || true
    for _ in $(seq 1 720); do xcode-select -p >/dev/null 2>&1 && break; sleep 5; done
    xcode-select -p >/dev/null 2>&1 || falta "las herramientas de Xcode" "Termina su instalación y vuelve a lanzar esto."
  fi
else
  faltan=()
  tengo curl || faltan+=(curl)
  tengo git  || faltan+=(git)
  { tengo c++ && tengo make; } || faltan+=(compilador)
  if [[ ${#faltan[@]} -gt 0 ]]; then
    echo "🔧 Faltan: ${faltan[*]}"
    sistema_instalar "${faltan[@]}" || true
  fi
fi
tengo curl || falta curl  "Hace falta para descargar CMake y los modelos (sudo apt install curl)."
tengo git  || falta git   "Instálalo (brew install git / sudo apt install git)."
tengo c++  || falta "un compilador de C++" "Mac: xcode-select --install · Linux: sudo apt install build-essential"
tengo make || tengo ninja || falta make "Instálalo (sudo apt install build-essential)."

# CMake: el proyecto pide 3.18 o más nuevo.  Si no hay uno válido se descarga uno portátil (sin administrador) a
# ~/.cece-local-ai/herramientas y, como último recurso, se instala con el gestor de paquetes.
cmake_ok() {
  tengo cmake || return 1
  local mayor="" menor=""
  read -r mayor menor < <(cmake --version | sed -n '1s/[^0-9]*\([0-9][0-9]*\)\.\([0-9][0-9]*\).*/\1 \2/p') || true
  [[ -n "$mayor" && -n "$menor" ]] && (( mayor > 3 || (mayor == 3 && menor >= 18) ))
}
conseguir_cmake() {
  if cmake_ok; then echo "✓ CMake ya instalado: se usa ese."; return 0; fi
  local v=3.31.6 so arq url="" dir bin=""
  so=$(uname -s); arq=$(uname -m); dir="${CECE_HOME:-$HOME/.cece-local-ai}/herramientas"
  case "$so-$arq" in
    Linux-x86_64)              url="cmake-$v-linux-x86_64.tar.gz";    bin="cmake-$v-linux-x86_64/bin" ;;
    Linux-aarch64|Linux-arm64) url="cmake-$v-linux-aarch64.tar.gz";   bin="cmake-$v-linux-aarch64/bin" ;;
    Darwin-*)                  url="cmake-$v-macos-universal.tar.gz"; bin="cmake-$v-macos-universal/CMake.app/Contents/bin" ;;
  esac
  if [[ -n "$url" ]]; then
    if [[ ! -x "$dir/$bin/cmake" ]]; then
      echo "⬇  No hay un CMake válido (hace falta 3.18 o más nuevo): descargo uno portátil (~40 MB)…"
      mkdir -p "$dir"
      curl -fL "https://github.com/Kitware/CMake/releases/download/v$v/$url" | tar -xz -C "$dir" || echo "  (no pude descargarlo)"
    fi
    if [[ -x "$dir/$bin/cmake" ]]; then
      PATH="$dir/$bin:$PATH"; export PATH
      if cmake_ok; then echo "✓ CMake portátil listo."; return 0; fi
    fi
  fi
  echo "⬇  Pruebo a instalar CMake con el gestor de paquetes…"
  if [[ "$(uname)" == "Darwin" ]]; then
    if tengo brew; then brew install cmake || true; fi
  else
    sistema_instalar cmake || true
  fi
  cmake_ok
}
conseguir_cmake || falta "CMake 3.18 o más nuevo" "Instálalo (brew install cmake / sudo apt install cmake / https://cmake.org/download)."

pedido="auto"; nativo=0
for arg in "$@"; do
  case "$arg" in
    --nativo) nativo=1 ;;
    *) pedido="$arg" ;;
  esac
done

flags=(-DCMAKE_BUILD_TYPE=Release)
lista=()
sycl_aparte=0

if [[ "$(uname)" == "Darwin" ]]; then
  lista=(metal); flags+=(-DGGML_METAL=ON)   # en un Mac: Metal y la CPU de Apple
else
  hay_vulkan() { command -v glslc >/dev/null && [[ -e /usr/include/vulkan/vulkan.h || -n "${VULKAN_SDK:-}" ]]; }
  gpus="$(command -v lspci >/dev/null && lspci | grep -iE 'vga|3d|display' || true)"
  if [[ "$pedido" == "auto" ]]; then
    if command -v nvcc >/dev/null || [[ -x /usr/local/cuda/bin/nvcc ]]; then lista+=(cuda); fi
    if command -v hipconfig >/dev/null; then lista+=(hip); fi
    if ! hay_vulkan && [[ -n "$gpus" ]]; then
      echo "🖥️  $gpus"
      echo "⬇  Vulkan hace funcionar NVIDIA, AMD e Intel: instalo sus paquetes de desarrollo (puede pedir tu contraseña)…"
      sistema_instalar vulkan || true
      hay_vulkan || echo "⚠ Sin Vulkan (faltan las cabeceras o glslc en esta distribución): sigo sin él."
    fi
    if hay_vulkan; then lista+=(vulkan); fi
    if command -v icpx >/dev/null; then lista+=(sycl); fi
  else
    IFS=',' read -r -a lista <<< "$pedido"
  fi
  for b in ${lista[@]+"${lista[@]}"}; do
    case "$b" in
      cuda)   export PATH="/usr/local/cuda/bin:$PATH"; flags+=(-DGGML_CUDA=ON) ;;  # RTX 20, 30, 40 y 50
      vulkan) flags+=(-DGGML_VULKAN=ON) ;;
      hip)    command -v hipconfig >/dev/null || falta ROCm "https://rocm.docs.amd.com"
              HIPCXX="$(hipconfig -l)/clang"; HIP_PATH="$(hipconfig -R)"; export HIPCXX HIP_PATH; flags+=(-DGGML_HIP=ON) ;;
      sycl)   sycl_aparte=1 ;;
      cpu|"") ;;
      *) echo "Backend desconocido: $b (usa cuda, vulkan, hip, sycl, metal o cpu)"; exit 1 ;;
    esac
  done
fi
if [[ $nativo == 1 ]]; then flags+=(-DCECE_UNIVERSAL=OFF -DGGML_NATIVE=ON); fi
[[ -n "${CECE_LLAMA_TAG:-}" ]] && flags+=(-DCECE_LLAMA_TAG="$CECE_LLAMA_TAG")
# Backends de GPU pedidos o detectados (sin contar "cpu", que siempre va)
con_gpu=""
for b in ${lista[@]+"${lista[@]}"}; do [[ -z "$b" || "$b" == cpu ]] || con_gpu+="$b "; done
[[ -n "$con_gpu" ]] || echo "⚠ Sin backend de GPU: el motor solo usará la CPU."

echo "👨‍🍳 Compilando cece-local-ai-run (${con_gpu}cpu). La primera vez descarga llama.cpp y tarda bastante…"
cmake -S . -B build "${flags[@]}"
nucleos="$(getconf _NPROCESSORS_ONLN 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)"
cmake --build build --config Release -j "$nucleos"

# SYCL (Intel Arc) necesita el compilador de oneAPI: se compila solo su biblioteca y se pone al lado.  [experimental]
if [[ $sycl_aparte == 1 && $nativo == 0 ]]; then
  # shellcheck disable=SC1091
  [[ -f /opt/intel/oneapi/setvars.sh ]] && set +u && source /opt/intel/oneapi/setvars.sh >/dev/null && set -u
  ggml="build/_deps/llama_cpp-src/ggml"
  if cmake -S "$ggml" -B build-sycl -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=icx -DCMAKE_CXX_COMPILER=icpx \
       -DBUILD_SHARED_LIBS=ON -DGGML_BACKEND_DL=ON -DGGML_NATIVE=OFF -DGGML_CPU=OFF -DGGML_SYCL=ON &&
     cmake --build build-sycl --target ggml-sycl -j "$nucleos"; then
    cp build-sycl/bin/libggml-sycl.so build/bin/ && echo "✓ libggml-sycl.so añadido"
  else
    echo "⚠ No se pudo compilar SYCL; Intel Arc seguirá funcionando por Vulkan."
  fi
fi

# Instalar: todo junto en una carpeta y un enlace en ~/.local/bin.
destino="${HOME}/.local/share/cece-local-ai/bin"
mkdir -p "$destino" "${HOME}/.local/bin"
cp -a build/bin/. "$destino/"
ln -sf "$destino/cece-local-ai-run" "${HOME}/.local/bin/cece-local-ai-run"
# Plugins para las IAs y carpeta de modelos (todos los modelos se guardan ahí)
datos="${CECE_HOME:-$([ "$(uname)" = Darwin ] && echo "$HOME/Library/Application Support/cece-local-ai" || echo "${XDG_DATA_HOME:-$HOME/.local/share}/cece-local-ai")}"
mkdir -p "$datos"
# La carpeta de modelos de versiones anteriores se llamaba "modelos"
if [ -d "$datos/modelos" ] && [ ! -e "$datos/Modelos" ]; then mv "$datos/modelos" "$datos/Modelos"; fi
mkdir -p "$datos/Modelos" "$datos/UserAndChats"
# Los plugins de serie van dentro del programa: se instalan solos al abrirlo (sin pisar los que hayas cambiado).
echo "✓ Instalado en $destino (enlace en ~/.local/bin/cece-local-ai-run) · plugins: $datos/plugins · modelos: $datos/Modelos · usuario y chats: $datos/UserAndChats"
case ":$PATH:" in
  *":${HOME}/.local/bin:"*) ;;
  *) echo "  Añade esto a tu ~/.zshrc o ~/.bashrc:  export PATH=\"\$HOME/.local/bin:\$PATH\"" ;;
esac
"$destino/cece-local-ai-run" equipo || true
echo
echo "  Siguiente:  cece-local-ai-run instalar qwen3.6-35b-a3b   y luego   cece-local-ai-run chat"
