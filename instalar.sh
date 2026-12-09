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
command -v curl  >/dev/null || falta curl  "Hace falta para descargar modelos."
# CMake: si no está instalado se descarga uno portátil (sin administrador) a ~/.cece-local-ai/herramientas
conseguir_cmake() {
  command -v cmake >/dev/null && return 0
  local v=3.31.6 so arq url dir
  so=$(uname -s); arq=$(uname -m); dir="${CECE_HOME:-$HOME/.cece-local-ai}/herramientas"
  case "$so-$arq" in
    Linux-x86_64)  url="cmake-$v-linux-x86_64.tar.gz"; bin="cmake-$v-linux-x86_64/bin" ;;
    Linux-aarch64|Linux-arm64) url="cmake-$v-linux-aarch64.tar.gz"; bin="cmake-$v-linux-aarch64/bin" ;;
    Darwin-*)      url="cmake-$v-macos-universal.tar.gz"; bin="cmake-$v-macos-universal/CMake.app/Contents/bin" ;;
    *) return 1 ;;
  esac
  if [[ ! -x "$dir/$bin/cmake" ]]; then
    echo "⬇  No hay CMake: descargo uno portátil (~40 MB)…"
    mkdir -p "$dir"
    curl -fL "https://github.com/Kitware/CMake/releases/download/v$v/$url" | tar -xz -C "$dir" || return 1
  fi
  export PATH="$dir/$bin:$PATH"
}
echo "🔧 Comprobando CMake…"
conseguir_cmake || true
command -v cmake >/dev/null || falta cmake "Instálalo (brew install cmake / sudo apt install cmake)."
command -v git   >/dev/null || falta git   "Instálalo (brew install git / sudo apt install git)."
command -v curl  >/dev/null || falta curl  "Hace falta para descargar modelos."
command -v c++   >/dev/null || falta "un compilador de C++" "Mac: xcode-select --install · Linux: sudo apt install build-essential"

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
      if pregunta "Vulkan hace funcionar NVIDIA, AMD e Intel. ¿Instalar sus paquetes de desarrollo (pide sudo)?"; then
        if command -v apt-get >/dev/null; then sudo apt-get install -y libvulkan-dev glslc spirv-headers mesa-vulkan-drivers
        elif command -v dnf >/dev/null; then sudo dnf install -y vulkan-loader-devel glslc spirv-headers-devel mesa-vulkan-drivers
        elif command -v pacman >/dev/null; then sudo pacman -S --needed vulkan-headers vulkan-icd-loader shaderc spirv-headers
        else echo "  Instala a mano: cabeceras de Vulkan, glslc y spirv-headers."; fi
      fi
    fi
    if hay_vulkan; then lista+=(vulkan); fi
    if command -v icpx >/dev/null; then lista+=(sycl); fi
  else
    IFS=',' read -r -a lista <<< "$pedido"
  fi
  for b in "${lista[@]}"; do
    case "$b" in
      cuda)   export PATH="/usr/local/cuda/bin:$PATH"; flags+=(-DGGML_CUDA=ON) ;;  # RTX 20, 30, 40 y 50
      vulkan) flags+=(-DGGML_VULKAN=ON) ;;
      hip)    command -v hipconfig >/dev/null || falta ROCm "https://rocm.docs.amd.com"
              export HIPCXX="$(hipconfig -l)/clang" HIP_PATH="$(hipconfig -R)"; flags+=(-DGGML_HIP=ON) ;;
      sycl)   sycl_aparte=1 ;;
      cpu|"") ;;
      *) echo "Backend desconocido: $b (usa cuda, vulkan, hip, sycl, metal o cpu)"; exit 1 ;;
    esac
  done
fi
if [[ $nativo == 1 ]]; then flags+=(-DCECE_UNIVERSAL=OFF -DGGML_NATIVE=ON); fi
[[ -n "${CECE_LLAMA_TAG:-}" ]] && flags+=(-DCECE_LLAMA_TAG="$CECE_LLAMA_TAG")
[[ ${#lista[@]} -eq 0 ]] && echo "⚠ Sin backend de GPU: el motor solo usará la CPU."

echo "👨‍🍳 Compilando cece-local-ai-run (${lista[*]:-} cpu). La primera vez descarga llama.cpp y tarda bastante…"
cmake -S . -B build "${flags[@]}"
nucleos="$(getconf _NPROCESSORS_ONLN 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)"
cmake --build build --config Release -j "$nucleos"

# SYCL (Intel Arc) necesita el compilador de oneAPI: se compila solo su biblioteca y se pone al lado.  [experimental]
if [[ $sycl_aparte == 1 && $nativo == 0 ]]; then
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
mkdir -p "$datos/modelos"
[ -d plugins ] && cp -a plugins "$datos/"
echo "✓ Instalado en $destino (enlace en ~/.local/bin/cece-local-ai-run) · plugins: $datos/plugins · modelos: $datos/modelos"
case ":$PATH:" in
  *":${HOME}/.local/bin:"*) ;;
  *) echo "  Añade esto a tu ~/.zshrc o ~/.bashrc:  export PATH=\"\$HOME/.local/bin:\$PATH\"" ;;
esac
"$destino/cece-local-ai-run" equipo || true
echo
echo "  Siguiente:  cece-local-ai-run instalar qwen3.6-35b-a3b   y luego   cece-local-ai-run chat"
