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

falta() { echo "✗ Falta $1. $2"; exit 1; }
pregunta() { read -r -p "$1 [S/n] " r || true; [[ -z "$r" || "$r" =~ ^[sSyY] ]]; }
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
  if [[ -n "$SUDO" ]] && ! tengo sudo; then echo "  No tengo permisos de administrador (falta sudo)."; return 1; fi
  gestor="$(gestor_paquetes)" || { echo "  No reconozco el gestor de paquetes de este sistema."; return 1; }
  read -r -a paquetes <<< "$(paquetes_de "$gestor" "$@" | tr '\n' ' ')"
  echo "⬇  Instalo con $gestor: ${paquetes[*]}"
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
    $SUDO $cmd "$p" || echo "  (no pude instalar $p)"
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
    echo "🔄 Poniendo al día con Homebrew: ${hay[*]}"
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
  echo "🔄 Poniendo al día: ${hay[*]} (puede pedir tu contraseña)"
  case "$gestor" in
    apt-get) { { [[ $apt_al_dia == 1 ]] || $SUDO apt-get update -qq; } && apt_al_dia=1 && $SUDO apt-get install -y -qq --only-upgrade "${hay[@]}"; } >/dev/null 2>&1 || echo "  (no pude ponerlos al día ahora)" ;;
    pkg)     pkg upgrade -y "${hay[@]}" >/dev/null 2>&1 || echo "  (no pude ponerlos al día ahora)" ;;
    dnf)     $SUDO dnf upgrade -y -q "${hay[@]}" >/dev/null 2>&1 || echo "  (no pude ponerlos al día ahora)" ;;
    zypper)  $SUDO zypper --non-interactive -q update "${hay[@]}" >/dev/null 2>&1 || echo "  (no pude ponerlos al día ahora)" ;;
    apk)     $SUDO apk add -q -u "${hay[@]}" >/dev/null 2>&1 || echo "  (no pude ponerlos al día ahora)" ;;
    pacman)  echo "  (Arch: para ponerlos al día, actualiza el sistema entero con «sudo pacman -Syu»)" ;;
  esac
  return 0
}

# El código: si esto es una copia de git en una rama y sin cambios tuyos, se trae lo último.  Si el instalador cambió,
# se vuelve a lanzar el nuevo.  (El instalador web ya trae el código: entonces no hace falta.)
actualizar_codigo() {
  [[ $actualizar == 1 && -z "${CECE_CODIGO_AL_DIA:-}" && -d .git ]] && tengo git || return 0
  git rev-parse --abbrev-ref --symbolic-full-name "@{u}" >/dev/null 2>&1 || return 0
  if [[ -n "$(git status --porcelain --untracked-files=no)" ]]; then echo "  (tienes cambios en el código: no lo actualizo)"; return 0; fi
  local antes
  antes="$(cksum < "$yo")"
  echo "🔄 Trayendo lo último de cece-local-ai-run…"
  git pull --ff-only -q || { echo "  (no pude actualizar el código: sigo con el que hay)"; return 0; }
  export CECE_CODIGO_AL_DIA=1
  if [[ "$(cksum < "$yo")" != "$antes" ]]; then
    echo "✓ Código actualizado: sigo con el instalador nuevo."
    exec bash "$yo" "$@"
  fi
  echo "✓ Código al día."
}

# 🤖 Modo agente en Linux: el ratón y el teclado van por X11 con libXtst (casi todos los escritorios ya la traen) y el
# OCR (leer la pantalla en texto) con tesseract.  En Wayland, además: grim, spectacle o gnome-screenshot para ver la pantalla e ydotool (con ydotoold) para el ratón.
agente_linux() {
  [[ "$(uname)" == Linux && $termux == 0 && -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]] || return 0
  if ! { ldconfig -p 2>/dev/null || /sbin/ldconfig -p 2>/dev/null || true; } | grep -q 'libXtst\.so\.6'; then
    echo "🤖 Para el modo agente (ratón y teclado) instalo libXtst…"
    sistema_instalar xtst || true
  fi
  # 👓 Leer la pantalla en texto (OCR) para los modelos que no ven imágenes: tesseract.
  if ! tengo tesseract; then
    echo "👓 Para que el agente lea la pantalla en texto (OCR) instalo tesseract…"
    sistema_instalar ocr || true
  fi
  # 🔊 Voz para el audio que crea el agente: espeak-ng.
  if ! tengo espeak-ng && ! tengo espeak; then
    echo "🔊 Para que el agente cree audio con voz instalo espeak-ng…"
    sistema_instalar espeak-ng || true
  fi
  if [[ -n "${WAYLAND_DISPLAY:-}" ]] && ! { tengo ydotool && { tengo grim || tengo spectacle || tengo gnome-screenshot; }; }; then
    echo "  (Wayland: para que el modo agente controle todas las apps, instala ydotool —y arranca ydotoold— y grim, spectacle o"
    echo "   gnome-screenshot; sin ellos solo maneja las apps de X11)"
  fi
}

# 🎬 ffmpeg: los vídeos que crea el agente, la cámara y ver en el móvil películas y series en cualquier formato
# (convertidas al vuelo con la gráfica).  En macOS, con Homebrew si lo hay.
multimedia() {
  [[ -z "${CI:-}" && -z "${CECE_SIN_FFMPEG:-}" ]] || return 0
  tengo ffmpeg && return 0
  echo "🎬 Para los vídeos del agente y las películas en el móvil instalo ffmpeg…"
  if [[ "$(uname)" == Darwin ]]; then
    if tengo brew; then brew install ffmpeg || true; else echo "  (sin Homebrew: instala ffmpeg a mano, brew install ffmpeg)"; fi
  else
    sistema_instalar ffmpeg || true
  fi
}

# 🦀 nvdriver (github.com/nvdriver/nvdriver): un driver del núcleo de Linux en Rust para las NVIDIA que mueve el CUDA de
# siempre.  Con «./instalar.sh nvdriver» se instala (versión fijada), pero cambia el driver de la gráfica y todavía está
# en pruebas: se pregunta antes (CECE_NVDRIVER=si para no preguntar).  Se quita con su uninstall.sh y vuelve el de NVIDIA.
NVDRIVER_COMMIT=b2e8705dceb4ff489a4bc79c0743a66586c1ed0c
instalar_nvdriver() {
  [[ "$(uname)" == Linux ]] || { echo "  (nvdriver solo existe en Linux)"; return 0; }
  [[ -d /sys/module/nvidia_rs ]] && { echo "✓ nvdriver ya está cargado"; return 0; }
  if ! cat /sys/bus/pci/devices/*/vendor 2>/dev/null | grep -q 0x10de; then echo "  (no veo ninguna NVIDIA: no instalo nvdriver)"; return 0; fi
  local dir="$datos/herramientas/nvdriver" r=""
  echo "🦀 nvdriver cambia el driver del núcleo de tu NVIDIA por uno en Rust (todavía en pruebas en muchas tarjetas)."
  echo "   Si algo va mal, se vuelve al de NVIDIA con:  sudo \"$dir/uninstall.sh\"  (y reiniciar)"
  if [[ "${CECE_NVDRIVER:-}" != si ]]; then
    if [[ -t 0 ]]; then read -r -p "   ¿Instalarlo ahora? [s/N] " r; [[ $r =~ ^[sSyY] ]] || { echo "   No lo instalo: Cece sigue con el driver de NVIDIA."; return 0; }
    else echo "   (sin terminal no pregunto: CECE_NVDRIVER=si ./instalar.sh nvdriver para instalarlo)"; return 0; fi
  fi
  [[ -x "$HOME/.cargo/bin/rustup" ]] && export PATH="$HOME/.cargo/bin:$PATH"
  tengo rustup || { echo "   ⚠ nvdriver necesita rustup (https://rustup.rs): no lo instalo."; return 0; }
  sistema_instalar cabeceras || true
  mkdir -p "$dir"
  if [[ ! -d "$dir/.git" ]]; then git -C "$dir" init -q; git -C "$dir" remote add origin https://github.com/nvdriver/nvdriver.git; fi
  if ! { git -C "$dir" fetch -q --depth 1 origin "$NVDRIVER_COMMIT" && git -C "$dir" checkout -q FETCH_HEAD; }; then
    echo "   ⚠ No pude bajar nvdriver: Cece sigue con el driver de NVIDIA."; return 0
  fi
  if (cd "$dir" && ./install.sh); then
    echo "✓ nvdriver instalado (si la imagen hace cosas raras: sudo \"$dir/uninstall.sh\" y reinicia)"
  else
    echo "   ⚠ nvdriver no se instaló (mira lo de arriba): Cece sigue con el driver de NVIDIA."
  fi
}

# 🐧 La app con ventana (Cece) usa GTK y WebKitGTK: si hay escritorio y faltan sus paquetes de desarrollo, se instalan.
# Sin ellos todo funciona igual y «cece app» abre el panel en el navegador.
app_linux() {
  [[ "$(uname)" == Linux && $termux == 0 && -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}${CI:-}" && -z "${CECE_SIN_APP:-}" ]] || return 0
  if ! { tengo pkg-config && { pkg-config --exists webkit2gtk-4.1 || pkg-config --exists webkit2gtk-4.0; }; }; then
    echo "🪟 Para la app con ventana (Cece) instalo GTK y WebKitGTK (sus paquetes de desarrollo)…"
    sistema_instalar webkit || true
  fi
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
actualizar_codigo "$@"
sistema_actualizar git curl compilador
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
  if cmake_ok; then
    echo "✓ CMake ya instalado: se usa ese."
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
    if hay_vulkan; then lista+=(vulkan); sistema_actualizar vulkan; fi
    if command -v icpx >/dev/null; then lista+=(sycl); fi
  else
    IFS=',' read -r -a lista <<< "$pedido"
  fi
  for b in ${lista[@]+"${lista[@]}"}; do
    case "$b" in
      cuda)   export PATH="/usr/local/cuda/bin:$PATH"; flags+=(-DGGML_CUDA=ON) ;;  # RTX 20, 30, 40 y 50
      nvdriver) export PATH="/usr/local/cuda/bin:$PATH"; flags+=(-DGGML_CUDA=ON); nvdriver_pedido=1 ;;  # CUDA sobre nvdriver
      vulkan) flags+=(-DGGML_VULKAN=ON) ;;
      hip)    command -v hipconfig >/dev/null || falta ROCm "https://rocm.docs.amd.com"
              HIPCXX="$(hipconfig -l)/clang"; HIP_PATH="$(hipconfig -R)"; export HIPCXX HIP_PATH; flags+=(-DGGML_HIP=ON) ;;
      sycl)   sycl_aparte=1 ;;
      cpu|"") ;;
      *) echo "Backend desconocido: $b (usa cuda, vulkan, nvdriver, hip, sycl, metal o cpu)"; exit 1 ;;
    esac
  done
fi
if [[ $nativo == 1 || $termux == 1 ]]; then flags+=(-DCECE_UNIVERSAL=OFF -DGGML_NATIVE=ON); fi
[[ -n "${CECE_LLAMA_TAG:-}" ]] && flags+=(-DCECE_LLAMA_TAG="$CECE_LLAMA_TAG")
# Backends de GPU pedidos o detectados (sin contar "cpu", que siempre va)
con_gpu=""
for b in ${lista[@]+"${lista[@]}"}; do [[ -z "$b" || "$b" == cpu ]] || con_gpu+="$b "; done
[[ -n "$con_gpu" ]] || echo "⚠ Sin backend de GPU: el motor solo usará la CPU."

# 🦀 Rust (opcional): los turnos de la gráfica y la RAM van en Rust si hay cargo; si no, en C++ (hacen lo mismo).
[[ -x "$HOME/.cargo/bin/cargo" ]] && export PATH="$HOME/.cargo/bin:$PATH"
if command -v cargo >/dev/null 2>&1; then
  [[ $actualizar == 1 ]] && command -v rustup >/dev/null 2>&1 && { rustup update stable >/dev/null 2>&1 || true; }
  echo "✓ Rust: $(cargo --version)"
else
  echo "  (sin Rust: los turnos de la gráfica y la RAM van en C++; para Rust instala rustup desde https://rustup.rs y vuelve a lanzar esto)"
fi

echo "👨‍🍳 Compilando cece-local-ai-run (${con_gpu}cpu). La primera vez descarga llama.cpp y tarda bastante…"
cmake -S . -B build "${flags[@]}"
nucleos="$(getconf _NPROCESSORS_ONLN 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)"
[[ $termux == 1 && $nucleos -gt 2 ]] && nucleos=2   # (un móvil se queda sin memoria compilando con más a la vez)
cmake --build build --config Release -j "$nucleos"

# 🔀 Lector ik_llama.cpp: lee el prompt más rápido en la CPU y el motor propio escribe.  Biblioteca aparte: si no se puede
# compilar, el programa lee con llama.cpp como antes.
echo "👨‍🍳 Compilando el lector ik_llama.cpp (lee el prompt; la primera vez descarga ik_llama.cpp y tarda)…"
if cmake --build build --config Release --target cece-ik -j "$nucleos" > build/lector-ik.log 2>&1; then
  echo "✓ Lector ik_llama.cpp listo"
else
  # (si no compila en este equipo, el programa lee con llama.cpp o con el motor propio: no es un error)
  echo "⚠ No se pudo compilar el lector ik_llama.cpp: el prompt lo leerá llama.cpp (detalles en build/lector-ik.log)"
  grep -E "error[: ]" build/lector-ik.log | head -n 25 || true
fi

# ⚡ ik_llama.cpp entero (su servidor): ejecuta los modelos que el motor propio aún no sabe, en vez de llama.cpp.
echo "👨‍🍳 Compilando ik_llama.cpp entero (motor de los modelos que el propio aún no sabe ejecutar; tarda)…"
if cmake --build build --config Release --target cece-ik-servidor -j "$nucleos" > build/ik-servidor.log 2>&1; then
  echo "✓ ik_llama.cpp entero listo (cece-ik-servidor)"
else
  echo "⚠ No se pudo compilar ik_llama.cpp entero: esos modelos los ejecutará llama.cpp (detalles en build/ik-servidor.log)"
  grep -E "error[: ]" build/ik-servidor.log | head -n 25 || true
fi

# 🌋 Magnitude (github.com/magnitudedev/magnitude, Apache 2.0): su motor en Rust.  Reparte el modelo entre la gráfica,
# la RAM y el SSD, deja la tabla Engram de Qwen4 y DeepSeek V4.1 en el SSD y usa la gráfica (CUDA, Vulkan o Metal).
if [[ -n "${CECE_SIN_MAGNITUDE:-}" ]]; then
  echo "  (CECE_SIN_MAGNITUDE: sin Magnitude)"
elif command -v cargo >/dev/null 2>&1; then
  echo "🌋 Compilando Magnitude (reparte el modelo entre gráfica, RAM y SSD; la primera vez tarda)…"
  if cmake --build build --config Release --target cece-magnitude > build/magnitude.log 2>&1; then
    echo "✓ Magnitude listo (cece-magnitude)"
  else
    echo "⚠ No se pudo compilar Magnitude: esos modelos los ejecutará ik_llama.cpp (detalles en build/magnitude.log)"
    grep -E "error[: ]|Magnitude:" build/magnitude.log | head -n 25 || true
  fi
else
  echo "  (sin Rust no hay Magnitude: los modelos que él ejecutaría los ejecuta ik_llama.cpp; instala rustup desde https://rustup.rs)"
fi

# 🪟 Cece, la app con ventana: GTK + WebKitGTK en Linux, Cocoa + WKWebView en macOS.
if [[ -z "${CECE_SIN_APP:-}" ]]; then
  echo "🪟 Compilando la app (Cece)…"
  if cmake --build build --config Release --target cece-app > build/app.log 2>&1; then
    echo "✓ App lista (cece-app)"
  elif grep -qE "No rule to make target|unknown target|No such target" build/app.log; then
    echo "  (sin GTK/WebKitGTK no hay app con ventana: «cece app» abre el panel en el navegador)"
  else
    echo "⚠ No se pudo compilar la app: «cece app» abrirá el panel en el navegador (detalles en build/app.log)"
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
    cp build-sycl/bin/libggml-sycl.so build/bin/ && echo "✓ libggml-sycl.so añadido"
  else
    echo "⚠ No se pudo compilar SYCL; Intel Arc seguirá funcionando por Vulkan."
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
  ln -sf "$destino/cece-local-ai-run" "${HOME}/.local/bin/cece" && echo "✓ Alias corto: cece (igual que cece-local-ai-run)"
else
  echo "  (ya hay otro «cece» en $otro: el alias corto no se crea)"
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
    echo "✓ App: Cece en ~/Applications (ábrela desde Launchpad o Spotlight)"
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
    tengo update-desktop-database && update-desktop-database "$apps" >/dev/null 2>&1 || true
    echo "✓ App: «Cece» en el menú de aplicaciones"
  fi
fi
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
# 🦀 nvdriver: Cece usa CUDA sobre él y, si se acepta, se instala el driver (mientras no esté cargado, el de NVIDIA).
if [[ $nvdriver_pedido == 1 ]]; then
  "$destino/cece-local-ai-run" config backend nvdriver >/dev/null 2>&1 || true
  echo "🦀 Cece usará la gráfica con CUDA sobre nvdriver."
  instalar_nvdriver
fi
# 📲 Cece para Android: la app del móvil (versión «android-latest» de GitHub), para dársela al móvil desde Cece → 📱 Móvil.
if [[ $termux == 0 ]] && curl -fsSL -o "$destino/cece.apk.nuevo" https://github.com/cece131015-ctrl/cece-local-ai-run/releases/download/android-latest/cece.apk 2>/dev/null; then
  mv -f "$destino/cece.apk.nuevo" "$destino/cece.apk" && echo "✓ App de Android lista para el móvil (Cece → 📱 Móvil)"
else
  rm -f "$destino/cece.apk.nuevo"
fi

# 📱 Termux: el móvil hace de servidor de casa (como homedroid, pero con Cece): la biblioteca es el almacenamiento del
# móvil (películas, música, fotos…), se ve y se convierte al vuelo desde otros equipos por la Wi-Fi (vinculándolos con
# el código), con la IA, la consola y, si quieres, SSH.  Arranca solo al encender el móvil con la app Termux:Boot.
termux_servidor() {
  [[ $termux == 1 ]] || return 0
  echo "📱 El móvil como servidor de Cece (biblioteca, IA y consola por la Wi-Fi)"
  if [[ ! -d "$HOME/storage/shared" ]] && tengo termux-setup-storage; then
    echo "   Dale permiso a Termux para ver tus archivos (sale un aviso de Android)…"
    termux-setup-storage || true
    sleep 3
  fi
  if [[ -d "$HOME/storage/shared" ]]; then
    "$destino/cece-local-ai-run" config biblioteca "$HOME/storage/shared" >/dev/null 2>&1 && echo "✓ Biblioteca: el almacenamiento del móvil (Movies, Music, DCIM, Download…)"
  fi
  tengo ffmpeg || sistema_instalar ffmpeg || true
  if ! tengo sshd && pregunta "   ¿Encender también SSH (entrar a la consola del móvil desde el PC, puerto 8022; te pedirá una contraseña)?"; then
    sistema_instalar openssh || true
    if tengo sshd; then echo "   Pon una contraseña con «passwd» y entra con: ssh -p 8022 $(whoami)@IP-DEL-MÓVIL"; fi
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
  echo "✓ Arranque solo: ~/.termux/boot/cece-servidor (instala la app Termux:Boot y ábrela una vez)"
  echo "   Ahora a mano: cece serve   ·   desde otro equipo: abre la dirección del móvil (puerto 8090) y escribe el código"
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
  echo "✓ La app se ha vuelto a abrir, ya actualizada (motor, app y panel)"
fi
"$destino/cece-local-ai-run" equipo || true
echo
echo "  Siguiente:  cece-local-ai-run instalar qwen3.6-35b-a3b   y luego   cece-local-ai-run chat"
echo "  Ajustes:    cece-local-ai-run config   ·   autocompletar con Tab:  source <(cece-local-ai-run completar bash)"
echo "  Poner todo al día más adelante:  cece-local-ai-run actualizar programa   (o vuelve a lanzar este instalador)"
