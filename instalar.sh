#!/usr/bin/env bash
# Compila e instala cece-local-ai-run en Linux y macOS, para cualquier gráfica.
#
#   ./instalar.sh                     detecta lo que hay: CUDA (NVIDIA), ROCm (AMD), Vulkan (NVIDIA, AMD, Intel), Metal (Mac)
#   ./instalar.sh cuda,vulkan         elige tú (cuda, vulkan, nvdriver, hip, sycl, metal, cpu); nvdriver = CUDA sobre
#                                     el driver nvdriver (Linux; pregunta antes de instalar el driver)
#   ./instalar.sh --nativo            solo para este equipo (compila más rápido, no sirve en otros)
#
# En Linux el resultado es universal: un programa y una biblioteca por backend y por tipo de CPU, que se cargan al
# arrancar según el equipo.  Para otra versión de llama.cpp:  CECE_LLAMA_TAG=b13000 ./instalar.sh
#
# Volver a lanzarlo lo pone todo al día: el código de cece-local-ai-run (si es una copia de git sin cambios tuyos), y
# git, curl, CMake, el compilador y Vulkan con el gestor de paquetes (Homebrew en el Mac).  Para no actualizar nada:
# CECE_SIN_ACTUALIZAR=1 ./instalar.sh   (en CI tampoco se actualiza).  llama.cpp sigue en su versión fijada.
set -euo pipefail
yo="$(cd "$(dirname "$0")" && pwd)/$(basename "$0")"
cd "$(dirname "$0")"
actualizar=1
apt_al_dia=0
[[ -n "${CECE_SIN_ACTUALIZAR:-}${CI:-}${GITHUB_ACTIONS:-}" ]] && actualizar=0

falta() { echo "✗ Missing $1. $2"; exit 1; }
pregunta() { read -r -p "$1 [Y/n] " r || true; [[ -z "$r" || "$r" =~ ^[sSyY] ]]; }
tengo() { command -v "$1" >/dev/null 2>&1; }
SUDO=""
[[ "$(id -u)" -ne 0 ]] && SUDO="sudo"
# 📱 Termux (Android 7+, arm64): paquetes con «pkg», sin sudo, sin escritorio; el móvil hace de servidor (ver abajo).
termux=0
if [[ -n "${TERMUX_VERSION:-}" || "${PREFIX:-}" == *com.termux* ]]; then termux=1; SUDO=""; fi

# Gestor de paquetes del sistema (apt, dnf, pacman, zypper, apk) y nombres de los paquetes de cada palabra clave:
# compilador, git, curl, cmake, vulkan.
gestor_paquetes() {
  local g
  [[ $termux == 1 ]] && { echo pkg; return 0; }
  for g in apt-get dnf pacman zypper apk; do
    if tengo "$g"; then echo "$g"; return 0; fi
  done
  return 1
}
paquetes_de() {
  local gestor="$1" w
  shift
  for w in "$@"; do
    case "$gestor:$w" in
      pkg:compilador)                  echo clang make binutils ;;
      pkg:vulkan)                      echo vulkan-headers vulkan-loader-android shaderc ;;
      pkg:ocr)                         echo tesseract ;;
      pkg:xtst|pkg:webkit|pkg:cabeceras) ;;
      apt-get:compilador)              echo build-essential ;;
      apt-get:vulkan)                  echo libvulkan-dev glslc spirv-headers mesa-vulkan-drivers ;;
      dnf:compilador|zypper:compilador) echo gcc-c++ make ;;
      dnf:vulkan)                      echo vulkan-loader-devel glslc spirv-headers-devel mesa-vulkan-drivers ;;
      zypper:vulkan)                   echo vulkan-devel shaderc spirv-headers ;;
      pacman:compilador)               echo base-devel ;;
      pacman:vulkan)                   echo vulkan-headers vulkan-icd-loader shaderc spirv-headers ;;
      apk:compilador)                  echo build-base ;;
      apk:vulkan)                      echo vulkan-headers vulkan-loader-dev shaderc spirv-headers ;;
      apt-get:xtst)                    echo libxtst6 ;;
      dnf:xtst)                        echo libXtst ;;
      zypper:xtst)                     echo libXtst6 ;;
      pacman:xtst|apk:xtst)            echo libxtst ;;
      apt-get:webkit)                  echo pkg-config libwebkit2gtk-4.1-dev ;;
      dnf:webkit)                      echo pkgconf-pkg-config webkit2gtk4.1-devel ;;
      zypper:webkit)                   echo pkg-config webkit2gtk3-devel ;;
      pacman:webkit)                   echo pkgconf webkit2gtk-4.1 ;;
      apk:webkit)                      echo pkgconf webkit2gtk-4.1-dev ;;
      apt-get:ocr)                     echo tesseract-ocr tesseract-ocr-spa tesseract-ocr-eng ;;
      dnf:ocr)                         echo tesseract tesseract-langpack-spa ;;
      zypper:ocr)                      echo tesseract-ocr tesseract-ocr-traineddata-spanish ;;
      pacman:ocr)                      echo tesseract tesseract-data-spa tesseract-data-eng ;;
      apk:ocr)                         echo tesseract-ocr tesseract-ocr-data-spa ;;
      apt-get:cabeceras)               echo "linux-headers-$(uname -r)" ;;
      dnf:cabeceras)                   echo "kernel-devel-$(uname -r)" ;;
      zypper:cabeceras)                echo kernel-devel ;;
      pacman:cabeceras|apk:cabeceras)  echo linux-headers ;;
      *)                               echo "$w" ;;
    esac
  done
}

# Instala paquetes del sistema con el gestor que haya.  Van uno a uno: si en esta distribución uno no existe, los
# demás se instalan igual.
sistema_instalar() {
  local gestor p cmd
  local paquetes=()
  if [[ -n "$SUDO" ]] && ! tengo sudo; then echo "  No administrator rights (sudo is missing)."; return 1; fi
  gestor="$(gestor_paquetes)" || { echo "  I don't know this system's package manager."; return 1; }
  read -r -a paquetes <<< "$(paquetes_de "$gestor" "$@" | tr '\n' ' ')"
  echo "⬇  Installing with $gestor: ${paquetes[*]}"
  case "$gestor" in
    apt-get) $SUDO apt-get update || true; cmd="apt-get install -y" ;;
    dnf)     cmd="dnf install -y" ;;
    pacman)  cmd="pacman -S --needed --noconfirm" ;;
    zypper)  cmd="zypper --non-interactive install" ;;
    apk)     cmd="apk add" ;;
    pkg)     pkg update -y >/dev/null 2>&1 || true; cmd="pkg install -y" ;;
  esac
  for p in "${paquetes[@]}"; do
    # shellcheck disable=SC2086
    $SUDO $cmd "$p" || echo "  (couldn't install $p)"
  done
  return 0
}

# Pone al día los paquetes que ya estén instalados (no instala los que falten).  En Arch no: allí no se hacen
# actualizaciones parciales (se dice cómo actualizar el sistema entero).
sistema_actualizar() {
  [[ $actualizar == 1 ]] || return 0
  local gestor p
  local paquetes=() hay=()
  if [[ "$(uname)" == "Darwin" ]]; then
    tengo brew || return 0
    for p in "$@"; do
      [[ "$p" == compilador ]] && continue
      brew list --versions "$p" >/dev/null 2>&1 && hay+=("$p")
    done
    [[ ${#hay[@]} -gt 0 ]] || return 0
    echo "🔄 Updating with Homebrew: ${hay[*]}"
    brew upgrade "${hay[@]}" >/dev/null 2>&1 || true
    return 0
  fi
  if [[ -n "$SUDO" ]] && ! tengo sudo; then return 0; fi
  gestor="$(gestor_paquetes)" || return 0
  read -r -a paquetes <<< "$(paquetes_de "$gestor" "$@" | tr '\n' ' ')"
  for p in "${paquetes[@]}"; do
    case "$gestor" in
      apt-get|pkg) dpkg -s "$p" >/dev/null 2>&1 && hay+=("$p") ;;
      dnf|zypper) rpm -q "$p" >/dev/null 2>&1 && hay+=("$p") ;;
      apk) apk info -e "$p" >/dev/null 2>&1 && hay+=("$p") ;;
      pacman) pacman -Q "$p" >/dev/null 2>&1 && hay+=("$p") ;;
    esac
  done
  [[ ${#hay[@]} -gt 0 ]] || return 0
  echo "🔄 Updating: ${hay[*]} (it may ask for your password)"
  case "$gestor" in
    apt-get) { { [[ $apt_al_dia == 1 ]] || $SUDO apt-get update -qq; } && apt_al_dia=1 && $SUDO apt-get install -y -qq --only-upgrade "${hay[@]}"; } >/dev/null 2>&1 || echo "  (couldn't update them now)" ;;
    pkg)     pkg upgrade -y "${hay[@]}" >/dev/null 2>&1 || echo "  (couldn't update them now)" ;;
    dnf)     $SUDO dnf upgrade -y -q "${hay[@]}" >/dev/null 2>&1 || echo "  (couldn't update them now)" ;;
    zypper)  $SUDO zypper --non-interactive -q update "${hay[@]}" >/dev/null 2>&1 || echo "  (couldn't update them now)" ;;
    apk)     $SUDO apk add -q -u "${hay[@]}" >/dev/null 2>&1 || echo "  (couldn't update them now)" ;;
    pacman)  echo "  (Arch: to update them, update the whole system with «sudo pacman -Syu»)" ;;
  esac
  return 0
}

# El código: si esto es una copia de git en una rama y sin cambios tuyos, se trae lo último.  Si el instalador cambió,
# se vuelve a lanzar el nuevo.  (El instalador web ya trae el código: entonces no hace falta.)
actualizar_codigo() {
  [[ $actualizar == 1 && -z "${CECE_CODIGO_AL_DIA:-}" && -d .git ]] && tengo git || return 0
  git rev-parse --abbrev-ref --symbolic-full-name "@{u}" >/dev/null 2>&1 || return 0
  if [[ -n "$(git status --porcelain --untracked-files=no)" ]]; then echo "  (you have changes in the code: not updating it)"; return 0; fi
  local antes
  antes="$(cksum < "$yo")"
  echo "🔄 Getting the latest cece-local-ai-run…"
  git pull --ff-only -q || { echo "  (couldn't update the code: keeping the current one)"; return 0; }
  export CECE_CODIGO_AL_DIA=1
  if [[ "$(cksum < "$yo")" != "$antes" ]]; then
    echo "✓ Code updated: going on with the new installer."
    exec bash "$yo" "$@"
  fi
  echo "✓ Code up to date."
}

# 🤖 Modo agente en Linux: el ratón y el teclado van por X11 con libXtst (casi todos los escritorios ya la traen) y el
# OCR (leer la pantalla en texto) con tesseract.  En Wayland, además: grim, spectacle o gnome-screenshot para ver la pantalla e ydotool (con ydotoold) para el ratón.
agente_linux() {
  [[ "$(uname)" == Linux && $termux == 0 && -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]] || return 0
  if ! { ldconfig -p 2>/dev/null || /sbin/ldconfig -p 2>/dev/null || true; } | grep -q 'libXtst\.so\.6'; then
    echo "🤖 For agent mode (mouse and keyboard) installing libXtst…"
    sistema_instalar xtst || true
  fi
  # 👓 Leer la pantalla en texto (OCR) para los modelos que no ven imágenes: tesseract.
  if ! tengo tesseract; then
    echo "👓 So the agent can read the screen as text (OCR), installing tesseract…"
    sistema_instalar ocr || true
  fi
  # 🔊 Voz para el audio que crea el agente: espeak-ng.
  if ! tengo espeak-ng && ! tengo espeak; then
    echo "🔊 So the agent can make spoken audio, installing espeak-ng…"
    sistema_instalar espeak-ng || true
  fi
  if [[ -n "${WAYLAND_DISPLAY:-}" ]] && ! { tengo ydotool && { tengo grim || tengo spectacle || tengo gnome-screenshot; }; }; then
    echo "  (Wayland: for agent mode to control every app, install ydotool —and start ydotoold— and grim, spectacle or"
    echo "   gnome-screenshot; without them it only handles X11 apps)"
  fi
}

# 🎬 ffmpeg: los vídeos que crea el agente, la cámara y ver en el móvil películas y series en cualquier formato
# (convertidas al vuelo con la gráfica).  En macOS, con Homebrew si lo hay.
multimedia() {
  [[ -z "${CI:-}" && -z "${CECE_SIN_FFMPEG:-}" ]] || return 0
  tengo ffmpeg && return 0
  echo "🎬 For agent videos and movies on the phone, installing ffmpeg…"
  if [[ "$(uname)" == Darwin ]]; then
    if tengo brew; then brew install ffmpeg || true; else echo "  (no Homebrew: install ffmpeg by hand, brew install ffmpeg)"; fi
  else
    sistema_instalar ffmpeg || true
  fi
}

# 🦀 nvdriver (github.com/nvdriver/nvdriver): un driver del núcleo de Linux en Rust para las NVIDIA que mueve el CUDA de
# siempre.  Con «./instalar.sh nvdriver» se instala (versión fijada), pero cambia el driver de la gráfica y todavía está
# en pruebas: se pregunta antes (CECE_NVDRIVER=si para no preguntar).  Se quita con su uninstall.sh y vuelve el de NVIDIA.
NVDRIVER_COMMIT=b2e8705dceb4ff489a4bc79c0743a66586c1ed0c
instalar_nvdriver() {
  [[ "$(uname)" == Linux ]] || { echo "  (nvdriver only exists on Linux)"; return 0; }
  [[ -d /sys/module/nvidia_rs ]] && { echo "✓ nvdriver is already loaded"; return 0; }
  if ! cat /sys/bus/pci/devices/*/vendor 2>/dev/null | grep -q 0x10de; then echo "  (no NVIDIA found: not installing nvdriver)"; return 0; fi
  local dir="$datos/herramientas/nvdriver" r=""
  echo "🦀 nvdriver swaps your NVIDIA kernel driver for one written in Rust (still experimental on many cards)."
  echo "   If something goes wrong, go back to NVIDIA's with:  sudo \"$dir/uninstall.sh\"  (and restart)"
  if [[ "${CECE_NVDRIVER:-}" != si ]]; then
    if [[ -t 0 ]]; then read -r -p "   Install it now? [y/N] " r; [[ $r =~ ^[sSyY] ]] || { echo "   Not installing it: Cece keeps the NVIDIA driver."; return 0; }
    else echo "   (no terminal, so no question: CECE_NVDRIVER=si ./instalar.sh nvdriver installs it)"; return 0; fi
  fi
  [[ -x "$HOME/.cargo/bin/rustup" ]] && export PATH="$HOME/.cargo/bin:$PATH"
  tengo rustup || { echo "   ⚠ nvdriver needs rustup (https://rustup.rs): not installing it."; return 0; }
  sistema_instalar cabeceras || true
  mkdir -p "$dir"
  if [[ ! -d "$dir/.git" ]]; then git -C "$dir" init -q; git -C "$dir" remote add origin https://github.com/nvdriver/nvdriver.git; fi
  if ! { git -C "$dir" fetch -q --depth 1 origin "$NVDRIVER_COMMIT" && git -C "$dir" checkout -q FETCH_HEAD; }; then
    echo "   ⚠ Couldn't download nvdriver: Cece keeps the NVIDIA driver."; return 0
  fi
  if (cd "$dir" && ./install.sh); then
    echo "✓ nvdriver installed (if the display acts up: sudo \"$dir/uninstall.sh\" and restart)"
  else
    echo "   ⚠ nvdriver wasn't installed (see above): Cece keeps the NVIDIA driver."
  fi
}

# 🐧 La app con ventana (Cece) usa GTK y WebKitGTK: si hay escritorio y faltan sus paquetes de desarrollo, se instalan.
# Sin ellos todo funciona igual y «cece app» abre el panel en el navegador.
app_linux() {
  [[ "$(uname)" == Linux && $termux == 0 && -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}${CI:-}" && -z "${CECE_SIN_APP:-}" ]] || return 0
  if ! { tengo pkg-config && { pkg-config --exists webkit2gtk-4.1 || pkg-config --exists webkit2gtk-4.0; }; }; then
    echo "🪟 For the windowed app (Cece) installing GTK and WebKitGTK (their development packages)…"
    sistema_instalar webkit || true
  fi
}

# Lo básico: compilador, make, git y curl.  Si falta algo se instala solo.
if [[ "$(uname)" == "Darwin" ]]; then
  if ! xcode-select -p >/dev/null 2>&1; then
    echo "⬇  The Xcode command line tools (compiler and git) are missing: their installer opens. Accept it and wait…"
    xcode-select --install >/dev/null 2>&1 || true
    for _ in $(seq 1 720); do xcode-select -p >/dev/null 2>&1 && break; sleep 5; done
    xcode-select -p >/dev/null 2>&1 || falta "the Xcode tools" "Finish their install and run this again."
  fi
else
  faltan=()
  tengo curl || faltan+=(curl)
  tengo git  || faltan+=(git)
  { tengo c++ && tengo make; } || faltan+=(compilador)
  if [[ ${#faltan[@]} -gt 0 ]]; then
    echo "🔧 Missing: ${faltan[*]}"
    sistema_instalar "${faltan[@]}" || true
  fi
fi
actualizar_codigo "$@"
sistema_actualizar git curl compilador
tengo curl || falta curl  "It's needed to download CMake and the models (sudo apt install curl)."
tengo git  || falta git   "Install it (brew install git / sudo apt install git)."
tengo c++  || falta "a C++ compiler" "Mac: xcode-select --install · Linux: sudo apt install build-essential"
tengo make || tengo ninja || falta make "Install it (sudo apt install build-essential)."

# CMake: el proyecto pide 3.18 o más nuevo.  Si no hay uno válido se descarga uno portátil (sin administrador) a
# ~/.cece-local-ai/herramientas y, como último recurso, se instala con el gestor de paquetes.
cmake_ok() {
  tengo cmake || return 1
  local mayor="" menor=""
  read -r mayor menor < <(cmake --version | sed -n '1s/[^0-9]*\([0-9][0-9]*\)\.\([0-9][0-9]*\).*/\1 \2/p') || true
  [[ -n "$mayor" && -n "$menor" ]] && (( mayor > 3 || (mayor == 3 && menor >= 18) ))
}
conseguir_cmake() {
  if cmake_ok; then
    echo "✓ CMake already installed: using it."
    case "$(command -v cmake)" in */herramientas/*) ;; *) sistema_actualizar cmake ;; esac
    return 0
  fi
  local v=3.31.6 so arq url="" dir bin=""
  so=$(uname -s); arq=$(uname -m); dir="${CECE_HOME:-$HOME/.cece-local-ai}/herramientas"
  case "$so-$arq" in
    Linux-x86_64)              url="cmake-$v-linux-x86_64.tar.gz";    bin="cmake-$v-linux-x86_64/bin" ;;
    Linux-aarch64|Linux-arm64) url="cmake-$v-linux-aarch64.tar.gz";   bin="cmake-$v-linux-aarch64/bin" ;;
    Darwin-*)                  url="cmake-$v-macos-universal.tar.gz"; bin="cmake-$v-macos-universal/CMake.app/Contents/bin" ;;
  esac
  if [[ -n "$url" ]]; then
    if [[ ! -x "$dir/$bin/cmake" ]]; then
      echo "⬇  No usable CMake (3.18 or newer is needed): downloading a portable one (~40 MB)…"
      mkdir -p "$dir"
      curl -fL "https://github.com/Kitware/CMake/releases/download/v$v/$url" | tar -xz -C "$dir" || echo "  (couldn't download it)"
    fi
    if [[ -x "$dir/$bin/cmake" ]]; then
      PATH="$dir/$bin:$PATH"; export PATH
      if cmake_ok; then echo "✓ Portable CMake ready."; return 0; fi
    fi
  fi
  echo "⬇  Trying to install CMake with the package manager…"
  if [[ "$(uname)" == "Darwin" ]]; then
    if tengo brew; then brew install cmake || true; fi
  else
    sistema_instalar cmake || true
  fi
  cmake_ok
}
conseguir_cmake || falta "CMake 3.18 or newer" "Install it (brew install cmake / sudo apt install cmake / https://cmake.org/download)."
agente_linux
multimedia
app_linux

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
nvdriver_pedido=0

if [[ "$(uname)" == "Darwin" ]]; then
  lista=(metal); flags+=(-DGGML_METAL=ON)   # en un Mac: Metal y la CPU de Apple
else
  hay_vulkan() { command -v glslc >/dev/null && [[ -e /usr/include/vulkan/vulkan.h || -n "${VULKAN_SDK:-}" ]]; }
  gpus=""
  if command -v lspci >/dev/null; then gpus="$(lspci | grep -iE 'vga|3d|display' || true)"; fi
  if [[ "$pedido" == "auto" ]]; then
    if command -v nvcc >/dev/null || [[ -x /usr/local/cuda/bin/nvcc ]]; then lista+=(cuda); fi
    if command -v hipconfig >/dev/null; then lista+=(hip); fi
    if ! hay_vulkan && [[ -n "$gpus" ]]; then
      echo "🖥️  $gpus"
      echo "⬇  Vulkan runs NVIDIA, AMD and Intel: installing its development packages (it may ask for your password)…"
      sistema_instalar vulkan || true
      hay_vulkan || echo "⚠ No Vulkan (this distribution lacks the headers or glslc): going on without it."
    fi
    if hay_vulkan; then lista+=(vulkan); sistema_actualizar vulkan; fi
    if command -v icpx >/dev/null; then lista+=(sycl); fi
  else
    IFS=',' read -r -a lista <<< "$pedido"
  fi
  # ⚡ CUDA solo para la NVIDIA de este equipo («120a-real» en una RTX 50): para todas las generaciones tarda horas.
  # CECE_CUDA_TODAS=1 la compila para todas (una copia que sirva en otros equipos).
  arq_cuda() {
    local caps soportadas c a r=""
    [[ -z "${CECE_CUDA_TODAS:-}" ]] || return 0
    caps="$(nvidia-smi --query-gpu=compute_cap --format=csv,noheader 2>/dev/null | tr -d ' .\r')" || return 0
    soportadas="$(nvcc --list-gpu-arch 2>/dev/null)" || return 0
    for c in $caps; do
      [[ "$c" =~ ^[0-9]+$ ]] || return 0
      grep -qx "compute_$c" <<< "$soportadas" || return 0
      a="$c"; [[ "$a" != 12? ]] || a="${a}a"
      [[ ";$r;" == *";$a-real;"* ]] || r+="${r:+;}$a-real"
    done
    echo "$r"
  }
  flags_cuda() {
    local a
    a="$(arq_cuda)"
    flags+=(-DGGML_CUDA=ON)
    if [[ -n "$a" ]]; then flags+=("-DCMAKE_CUDA_ARCHITECTURES=$a"); echo "✓ CUDA only for this computer's NVIDIA ($a): much faster to build"
    else flags+=(-UCMAKE_CUDA_ARCHITECTURES); echo "  CUDA for every NVIDIA generation: building it can take hours."; fi
    con_cuda=1
  }
  for b in ${lista[@]+"${lista[@]}"}; do
    case "$b" in
      cuda)   export PATH="/usr/local/cuda/bin:$PATH"; flags_cuda ;;
      nvdriver) export PATH="/usr/local/cuda/bin:$PATH"; flags_cuda; nvdriver_pedido=1 ;;  # CUDA sobre nvdriver
      vulkan) flags+=(-DGGML_VULKAN=ON) ;;
      hip)    command -v hipconfig >/dev/null || falta ROCm "https://rocm.docs.amd.com"
              HIPCXX="$(hipconfig -l)/clang"; HIP_PATH="$(hipconfig -R)"; export HIPCXX HIP_PATH; flags+=(-DGGML_HIP=ON) ;;
      sycl)   sycl_aparte=1 ;;
      cpu|"") ;;
      *) echo "Unknown backend: $b (use cuda, vulkan, nvdriver, hip, sycl, metal or cpu)"; exit 1 ;;
    esac
  done
fi
if [[ $nativo == 1 || $termux == 1 ]]; then flags+=(-DCECE_UNIVERSAL=OFF -DGGML_NATIVE=ON); fi
[[ -n "${CECE_LLAMA_TAG:-}" ]] && flags+=(-DCECE_LLAMA_TAG="$CECE_LLAMA_TAG")
# Backends de GPU pedidos o detectados (sin contar "cpu", que siempre va)
con_gpu=""
for b in ${lista[@]+"${lista[@]}"}; do [[ -z "$b" || "$b" == cpu ]] || con_gpu+="$b "; done
[[ -n "$con_gpu" ]] || echo "⚠ No GPU backend: the engine will only use the CPU."

# 🦀 Rust (opcional): los plugins de GitHub y los turnos de la gráfica y la RAM (sin cargo, los turnos van en C++).
[[ -x "$HOME/.cargo/bin/cargo" ]] && export PATH="$HOME/.cargo/bin:$PATH"
if command -v cargo >/dev/null 2>&1; then
  [[ $actualizar == 1 ]] && command -v rustup >/dev/null 2>&1 && { rustup update stable >/dev/null 2>&1 || true; }
  echo "✓ Rust: $(cargo --version)"
else
  echo "  (no Rust: no plugins from GitHub, no Cece Gigant Model Motor and no LocalMaxxer; for Rust install rustup from https://rustup.rs and run this again)"
fi

echo "👨‍🍳 Building cece-local-ai-run (${con_gpu}cpu). The first time it downloads the sources and takes a while…"
cmake -S . -B build "${flags[@]}"
nucleos="$(getconf _NPROCESSORS_ONLN 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)"
[[ $termux == 1 && $nucleos -gt 2 ]] && nucleos=2   # (un móvil se queda sin memoria compilando con más a la vez)
if [[ "${con_cuda:-0}" == 1 && -r /proc/meminfo ]]; then   # (cada archivo de CUDA puede pedir más de 1 GB)
  tope="$(awk '/^MemTotal/ {n = int($2 / 2097152); print (n < 2 ? 2 : n)}' /proc/meminfo)"
  if [[ "$nucleos" -gt "$tope" ]]; then nucleos="$tope"; fi
fi
cmake --build build --config Release -j "$nucleos"

# 🔀 Lector ik_llama.cpp: lee el prompt más rápido en la CPU y el motor propio escribe.  Biblioteca aparte: si no se puede
# compilar, el programa lee con llama.cpp como antes.
echo "👨‍🍳 Building the ik_llama.cpp reader (it reads the prompt; the first time it downloads ik_llama.cpp and takes a while)…"
if cmake --build build --config Release --target cece-ik -j "$nucleos" > build/lector-ik.log 2>&1; then
  echo "✓ ik_llama.cpp reader ready"
else
  # (si no compila en este equipo, el programa lee con llama.cpp o con el motor propio: no es un error)
  echo "⚠ The ik_llama.cpp reader couldn't be built: the own engine reads the prompt (details in build/lector-ik.log)"
  grep -E "error[: ]" build/lector-ik.log | head -n 25 || true
fi

# ⚡ ik_llama.cpp entero (su servidor): ejecuta los modelos que el motor propio aún no sabe, en vez de llama.cpp.
echo "👨‍🍳 Building the full ik_llama.cpp (the engine for the models the own engine can't run yet; it takes a while)…"
if cmake --build build --config Release --target cece-ik-servidor -j "$nucleos" > build/ik-servidor.log 2>&1; then
  echo "✓ Full ik_llama.cpp ready (cece-ik-servidor)"
else
  echo "⚠ The full ik_llama.cpp couldn't be built: llama.cpp (the backup) runs those models (details in build/ik-servidor.log)"
  grep -E "error[: ]" build/ik-servidor.log | head -n 25 || true
fi

# 🌋 Magnitude (github.com/magnitudedev/magnitude, Apache 2.0): su motor en Rust.  Reparte el modelo entre la gráfica,
# la RAM y el SSD, deja la tabla Engram de Qwen4 y DeepSeek V4.1 en el SSD y usa la gráfica (CUDA, Vulkan o Metal).
if [[ -n "${CECE_SIN_MAGNITUDE:-}" ]]; then
  echo "  (CECE_SIN_MAGNITUDE: no Cece Gigant Model Motor)"
elif command -v cargo >/dev/null 2>&1; then
  echo "🌋 Building Cece Gigant Model Motor (it splits the model across GPU, RAM and SSD; the first time takes a while)…"
  if cmake --build build --config Release --target cece-gigant > build/magnitude.log 2>&1; then
    echo "✓ Cece Gigant Model Motor ready (cece-gigant)"
  else
    echo "⚠ Cece Gigant Model Motor couldn't be built: ik_llama.cpp runs those models (details in build/magnitude.log)"
    grep -E "error[: ]|Magnitude:" build/magnitude.log | head -n 25 || true
  fi
else
  echo "  (without Rust there's no Cece Gigant Model Motor: ik_llama.cpp runs the models it would run; install rustup from https://rustup.rs)"
fi

# 🏁 LocalMaxxer (github.com/LocalMaxxer/LocalMaxxer, MIT): solo su motor, en Rust y Vulkan.  Para los modelos MoE que no caben
# enteros en una gráfica dedicada.  Solo en Linux x64 (en los Mac la memoria es toda una, y no hay glslang hecho para ARM).
if [[ -n "${CECE_SIN_LOCALMAXXER:-}" ]]; then
  echo "  (CECE_SIN_LOCALMAXXER: no LocalMaxxer)"
elif [[ $termux == 0 && "$(uname -sm)" == "Linux x86_64" ]] && command -v cargo >/dev/null 2>&1; then
  echo "🏁 Building LocalMaxxer (for MoE models that don't fit in the graphics card; a couple of minutes)…"
  if cmake --build build --config Release --target cece-localmaxxer > build/localmaxxer.log 2>&1; then
    echo "✓ LocalMaxxer ready (cece-localmaxxer)"
  else
    echo "⚠ LocalMaxxer couldn't be built: the other engines run those models (details in build/localmaxxer.log)"
    grep -E "error[: ]|LocalMaxxer:" build/localmaxxer.log | head -n 25 || true
  fi
fi

# 🪟 Cece, la app con ventana: GTK + WebKitGTK en Linux, Cocoa + WKWebView en macOS.
if [[ -z "${CECE_SIN_APP:-}" ]]; then
  echo "🪟 Building the app (Cece)…"
  if cmake --build build --config Release --target cece-app > build/app.log 2>&1; then
    echo "✓ App ready (cece-app)"
  elif grep -qE "No rule to make target|unknown target|No such target" build/app.log; then
    echo "  (without GTK/WebKitGTK there's no windowed app: «cece app» opens the panel in the browser)"
  else
    echo "⚠ The app couldn't be built: «cece app» opens the panel in the browser (details in build/app.log)"
    grep -E "error[: ]" build/app.log | head -n 25 || true
  fi
fi

# SYCL (Intel Arc) necesita el compilador de oneAPI: se compila solo su biblioteca y se pone al lado.  [experimental]
if [[ $sycl_aparte == 1 && $nativo == 0 ]]; then
  # shellcheck disable=SC1091
  [[ -f /opt/intel/oneapi/setvars.sh ]] && set +u && source /opt/intel/oneapi/setvars.sh >/dev/null && set -u
  ggml="build/_deps/llama_cpp-src/ggml"
  if cmake -S "$ggml" -B build-sycl -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=icx -DCMAKE_CXX_COMPILER=icpx \
       -DBUILD_SHARED_LIBS=ON -DGGML_BACKEND_DL=ON -DGGML_NATIVE=OFF -DGGML_CPU=OFF -DGGML_SYCL=ON &&
     cmake --build build-sycl --target ggml-sycl -j "$nucleos"; then
    cp build-sycl/bin/libggml-sycl.so build/bin/ && echo "✓ libggml-sycl.so added"
  else
    echo "⚠ SYCL couldn't be built; Intel Arc keeps working through Vulkan."
  fi
fi

# Instalar: todo junto en una carpeta y un enlace en ~/.local/bin.
destino="${HOME}/.local/share/cece-local-ai/bin"
mkdir -p "$destino" "${HOME}/.local/bin"
# ¿Está abierta la app?  Al acabar se vuelve a abrir, ya al día (motor, app y panel).
app_abierta=0
if command -v pgrep >/dev/null 2>&1 && { pgrep -f "$destino/cece-app" >/dev/null 2>&1 || pgrep -f "Cece.app/Contents/MacOS/Cece" >/dev/null 2>&1; }; then
  app_abierta=1
fi
# Se borra cada archivo antes de copiar el nuevo: así se puede reemplazar aunque el programa esté abierto
# (actualizar programa), sin «Text file busy».
for f in build/bin/*; do
  rm -rf "${destino:?}/$(basename "$f")"
  cp -a "$f" "$destino/"
done
ln -sf "$destino/cece-local-ai-run" "${HOME}/.local/bin/cece-local-ai-run"
# (en Termux, ~/.local/bin no está en el PATH: el enlace va también a $PREFIX/bin)
[[ $termux == 1 && -n "${PREFIX:-}" ]] && ln -sf "$destino/cece-local-ai-run" "$PREFIX/bin/cece-local-ai-run" && ln -sf "$destino/cece-local-ai-run" "$PREFIX/bin/cece"
# Alias corto: «cece» hace lo mismo (si ya hay otro programa llamado cece, no se pisa).
otro="$(command -v cece 2>/dev/null || true)"
if [[ -z "$otro" || "$otro" == "${HOME}/.local/bin/cece" ]]; then
  ln -sf "$destino/cece-local-ai-run" "${HOME}/.local/bin/cece" && echo "✓ Short alias: cece (same as cece-local-ai-run)"
else
  echo "  (there's already another «cece» in $otro: the short alias isn't made)"
fi
# 🪟 La app: «Cece» en el menú de aplicaciones (Linux) o en ~/Applications (macOS).
if [[ -x "$destino/cece-app" ]]; then
  if [[ "$(uname)" == Darwin ]]; then
    app="$HOME/Applications/Cece.app"
    rm -rf "$app"
    mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
    cp "$destino/cece-app" "$app/Contents/MacOS/Cece"
    version="$("$destino/cece-local-ai-run" --version 2>/dev/null | awk '{print $2}')"
    cat > "$app/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleName</key><string>Cece</string>
  <key>CFBundleDisplayName</key><string>Cece</string>
  <key>CFBundleIdentifier</key><string>io.github.cece131015.cece</string>
  <key>CFBundleExecutable</key><string>Cece</string>
  <key>CFBundleIconFile</key><string>cece</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>${version:-1.0}</string>
  <key>CFBundleVersion</key><string>${version:-1.0}</string>
  <key>LSMinimumSystemVersion</key><string>11.0</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>NSMicrophoneUsageDescription</key><string>To talk to the AI: your voice is turned into text in this computer.</string>
  <key>NSAppTransportSecurity</key><dict><key>NSAllowsLocalNetworking</key><true/></dict>
</dict></plist>
PLIST
    if [[ -f "$destino/cece-icono.png" ]] && tengo sips && tengo iconutil; then
      set_iconos="$(mktemp -d)/cece.iconset"
      mkdir -p "$set_iconos"
      for t in 16 32 128 256 512; do
        sips -z "$t" "$t" "$destino/cece-icono.png" --out "$set_iconos/icon_${t}x${t}.png" >/dev/null 2>&1 || true
        sips -z $((t * 2)) $((t * 2)) "$destino/cece-icono.png" --out "$set_iconos/icon_${t}x${t}@2x.png" >/dev/null 2>&1 || true
      done
      iconutil -c icns "$set_iconos" -o "$app/Contents/Resources/cece.icns" >/dev/null 2>&1 || true
    fi
    codesign --force --sign - "$app" >/dev/null 2>&1 || true
    echo "✓ App: Cece in ~/Applications (open it from Launchpad or Spotlight)"
  else
    apps="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
    mkdir -p "$apps"
    cat > "$apps/cece.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=Cece
Comment=IA local: panel, chat, modelos y agentes
Exec="$destino/cece-app"
Icon=$destino/cece-icono.png
Terminal=false
Categories=Development;Utility;
StartupWMClass=cece-app
DESKTOP
    if tengo update-desktop-database; then update-desktop-database "$apps" >/dev/null 2>&1 || true; fi
    echo "✓ App: «Cece» in the applications menu"
  fi
fi
# Plugins para las IAs y carpeta de modelos (todos los modelos se guardan ahí)
datos="${CECE_HOME:-$([ "$(uname)" = Darwin ] && echo "$HOME/Library/Application Support/cece-local-ai" || echo "${XDG_DATA_HOME:-$HOME/.local/share}/cece-local-ai")}"
mkdir -p "$datos"
# La carpeta de modelos de versiones anteriores se llamaba "modelos"
if [ -d "$datos/modelos" ] && [ ! -e "$datos/Modelos" ]; then mv "$datos/modelos" "$datos/Modelos"; fi
mkdir -p "$datos/Modelos" "$datos/UserAndChats"
# Los plugins de serie van dentro del programa: se instalan solos al abrirlo (sin pisar los que hayas cambiado).
echo "✓ Installed in $destino (link in ~/.local/bin/cece-local-ai-run) · plugins: $datos/plugins · models: $datos/Modelos · user and chats: $datos/UserAndChats"
case ":$PATH:" in
  *":${HOME}/.local/bin:"*) ;;
  *) echo "  Add this to your ~/.zshrc or ~/.bashrc:  export PATH=\"\$HOME/.local/bin:\$PATH\"" ;;
esac
# 🦀 nvdriver: Cece usa CUDA sobre él y, si se acepta, se instala el driver (mientras no esté cargado, el de NVIDIA).
if [[ $nvdriver_pedido == 1 ]]; then
  "$destino/cece-local-ai-run" config backend nvdriver >/dev/null 2>&1 || true
  echo "🦀 Cece will use the GPU with CUDA on top of nvdriver."
  instalar_nvdriver
fi
# 📲 Cece para Android: la app del móvil (versión «android-latest» de GitHub), para dársela al móvil desde Cece → 📱 Móvil.
rm -f "$destino/cece-magnitude"  # (ahora es cece-gigant)
if [[ $termux == 0 ]] && curl -fsSL -o "$destino/cece.apk.nuevo" https://github.com/cece131015-ctrl/cece-local-ai-run/releases/download/android-latest/cece.apk 2>/dev/null; then
  mv -f "$destino/cece.apk.nuevo" "$destino/cece.apk" && echo "✓ Android app ready for the phone (Cece → 📱 Phone)"
else
  rm -f "$destino/cece.apk.nuevo"
fi

# 📱 Termux: el móvil hace de servidor de casa (como homedroid, pero con Cece): la biblioteca es el almacenamiento del
# móvil (películas, música, fotos…), se ve y se convierte al vuelo desde otros equipos por la Wi-Fi (vinculándolos con
# el código), con la IA, la consola y, si quieres, SSH.  Arranca solo al encender el móvil con la app Termux:Boot.
termux_servidor() {
  [[ $termux == 1 ]] || return 0
  echo "📱 The phone as a Cece server (library, AI and console over Wi-Fi)"
  if [[ ! -d "$HOME/storage/shared" ]] && tengo termux-setup-storage; then
    echo "   Give Termux permission to see your files (Android shows a prompt)…"
    termux-setup-storage || true
    sleep 3
  fi
  if [[ -d "$HOME/storage/shared" ]]; then
    "$destino/cece-local-ai-run" config biblioteca "$HOME/storage/shared" >/dev/null 2>&1 && echo "✓ Library: the phone's storage (Movies, Music, DCIM, Download…)"
  fi
  tengo ffmpeg || sistema_instalar ffmpeg || true
  if ! tengo sshd && pregunta "   Also turn on SSH (open the phone's console from the PC, port 8022; it will ask for a password)?"; then
    sistema_instalar openssh || true
    if tengo sshd; then echo "   Set a password with «passwd» and log in with: ssh -p 8022 $(whoami)@PHONE-IP"; fi
  fi
  mkdir -p "$HOME/.termux/boot"
  cat > "$HOME/.termux/boot/cece-servidor" <<BOOT
#!/data/data/com.termux/files/usr/bin/sh
# Hecho por cece-local-ai-run: arranca Cece (y SSH si está) al encender el móvil (con la app Termux:Boot).
termux-wake-lock
command -v sshd >/dev/null 2>&1 && sshd
exec "$destino/cece-local-ai-run" serve --sin-revisar > "$HOME/.cece-servidor.log" 2>&1
BOOT
  chmod 700 "$HOME/.termux/boot/cece-servidor"
  echo "✓ Starts by itself: ~/.termux/boot/cece-servidor (install the Termux:Boot app and open it once)"
  echo "   By hand now: cece serve   ·   from another device: open the phone's address (port 8090) and type the code"
}
termux_servidor

# 🔌 Claude Code, Codex, OpenCode, Continue, Aider: si están instalados, cece se añade como una opción más (su cuenta de
# siempre sigue siendo la de por defecto).  Lo hace cada instalación y cada actualización.
if [[ -z "${CECE_SIN_INTEGRAR:-}" ]]; then
  "$destino/cece-local-ai-run" integrate --auto || true
fi
if [[ $app_abierta == 1 ]]; then
  pkill -TERM -f "$destino/cece-app" >/dev/null 2>&1 || true
  pkill -TERM -f "Cece.app/Contents/MacOS/Cece" >/dev/null 2>&1 || true
  sleep 3
  if [[ "$(uname)" == Darwin && -d "$HOME/Applications/Cece.app" ]]; then
    open "$HOME/Applications/Cece.app" || true
  elif [[ -x "$destino/cece-app" ]]; then
    nohup "$destino/cece-app" >/dev/null 2>&1 &
  fi
  echo "✓ The app opened again, now updated (engine, app and panel)"
fi
"$destino/cece-local-ai-run" equipo || true
echo
echo "  Next:  cece-local-ai-run install qwen3.6-35b-a3b   and then   cece-local-ai-run chat"
echo "  Settings:    cece-local-ai-run config   ·   Tab completion:  source <(cece-local-ai-run completion bash)"
echo "  Update everything later:  cece-local-ai-run update program   (or run this installer again)"
# 🎯 Para qué lo vas a usar (tres cosas como mucho): solo la primera vez y con alguien delante.  Con «curl | bash» la entrada es el
# propio instalador: se pregunta por la terminal.
if [[ -z "${CECE_SIN_PREGUNTAR:-}${CI:-}" && $app_abierta != 1 && -t 1 ]] && { : < /dev/tty; } 2>/dev/null; then
  "$destino/cece-local-ai-run" quiz --primera < /dev/tty || true
fi
