# Compila e instala cece-local-ai-run en Windows, para cualquier gráfica.
#
#   .\instalar.ps1                    detecta lo que hay: CUDA (NVIDIA) y/o Vulkan (NVIDIA, AMD, Intel)
#   .\instalar.ps1 -Backends cuda,vulkan
#   .\instalar.ps1 -Backends vulkan,hip      + ROCm para Radeon (necesita el AMD HIP SDK y Ninja)  [experimental]
#   .\instalar.ps1 -Backends vulkan,sycl     + SYCL para Intel Arc (necesita Intel oneAPI y Ninja)  [experimental]
#   .\instalar.ps1 -Nativo                   solo para este PC (compila más rápido, no sirve en otros equipos)
#
# El resultado es universal: un programa y una biblioteca por backend y por tipo de CPU; al arrancar carga los que
# este equipo puede usar.  Necesita Visual Studio 2022 Build Tools (C++) y Git; si falta CMake, lo descarga solo.
param([string]$Backends = "auto", [switch]$Nativo)
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

function Falta($que, $como) { Write-Host "✗ Falta $que. $como" -ForegroundColor Red; exit 1 }
function Pregunta($q) { $r = Read-Host "$q [S/n]"; return ($r -eq "" -or $r -match "^[sSyY]") }

function ConseguirCMake {
    # 1) ¿Ya hay CMake? Entonces se salta todo este paso.
    if (Get-Command cmake -ErrorAction SilentlyContinue) { Write-Host "✓ CMake ya instalado: se usa ese." -ForegroundColor Green; return }
    $c = Join-Path $env:ProgramFiles "CMake\bin"
    if (Test-Path (Join-Path $c "cmake.exe")) { $env:Path = "$c;$env:Path"; Write-Host "✓ CMake encontrado." -ForegroundColor Green; return }
    $vsw = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vsw) {
        $vs = & $vsw -latest -products * -property installationPath
        $cm = if ($vs) { Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin" }
        if ($cm -and (Test-Path (Join-Path $cm "cmake.exe"))) { $env:Path = "$cm;$env:Path"; Write-Host "✓ CMake de Visual Studio." -ForegroundColor Green; return }
    }
    # 2) No hay: se descarga lo necesario (CMake portátil, sin administrador ni winget) y se usa en esta instalación.
    $dir = Join-Path $env:LOCALAPPDATA "cece-local-ai\herramientas"
    $bin = Join-Path $dir "cmake-3.31.6-windows-x86_64\bin"
    if (-not (Test-Path (Join-Path $bin "cmake.exe"))) {
        Write-Host "⬇  No hay CMake: descargando lo necesario (~40 MB)…" -ForegroundColor Yellow
        New-Item -ItemType Directory -Force -Path $dir | Out-Null
        $zip = Join-Path $dir "cmake.zip"
        $url = "https://github.com/Kitware/CMake/releases/download/v3.31.6/cmake-3.31.6-windows-x86_64.zip"
        try {
            [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
            $ProgressPreference = "SilentlyContinue"
            Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $zip
            Expand-Archive -Force -Path $zip -DestinationPath $dir
        } catch { Falta "CMake" "No pude descargarlo ($($_.Exception.Message)). Instálalo a mano: winget install Kitware.CMake" }
        Remove-Item $zip -ErrorAction SilentlyContinue
    }
    if (-not (Test-Path (Join-Path $bin "cmake.exe"))) { Falta "CMake" "La descarga no dejó cmake.exe en $bin" }
    $env:Path = "$bin;$env:Path"
    Write-Host "✓ CMake listo en $bin" -ForegroundColor Green
}
ConseguirCMake
if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) { Falta "CMake" "winget install Kitware.CMake" }
if (-not (Get-Command git -ErrorAction SilentlyContinue)) { Falta "Git" "winget install Git.Git" }
if (-not (Get-Command curl.exe -ErrorAction SilentlyContinue)) { Falta "curl" "Viene con Windows 10/11; actualiza Windows." }
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere) -or -not (& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath)) {
    Write-Host "⬇  Falta Visual Studio 2022 Build Tools con C++: lo instalo con winget (~6 GB, tarda bastante)…" -ForegroundColor Yellow
    if (-not (Get-Command winget -ErrorAction SilentlyContinue)) { Falta "Visual Studio 2022 Build Tools con C++" "No hay winget. Instálalo desde https://visualstudio.microsoft.com/visual-cpp-build-tools/ marcando 'Desarrollo para el escritorio con C++'." }
    winget install --id Microsoft.VisualStudio.2022.BuildTools -e --silent --accept-package-agreements --accept-source-agreements --override "--add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --passive --norestart"
    if (-not (Test-Path $vswhere) -or -not (& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath)) { Falta "Visual Studio 2022 Build Tools con C++" "La instalación no terminó. Reinicia el equipo y vuelve a lanzar el instalador." }
    Write-Host "✓ Visual Studio Build Tools instalado." -ForegroundColor Green
}

# ¿Qué gráficas hay?
$gpus = @(Get-CimInstance Win32_VideoController | ForEach-Object { $_.Name })
$hayNvidia = $gpus | Where-Object { $_ -match "NVIDIA|GeForce|RTX|Quadro" }
$hayAmd = $gpus | Where-Object { $_ -match "AMD|Radeon" }
$hayIntel = $gpus | Where-Object { $_ -match "Intel.*Arc|Arc\(TM\)|Intel.*Graphics" }
Write-Host "🖥️  Gráficas: $($gpus -join ' · ')"

function VulkanSdk {
    if ($env:VULKAN_SDK) { return $env:VULKAN_SDK }
    return [Environment]::GetEnvironmentVariable("VULKAN_SDK", "Machine")
}
$cudaOk = $env:CUDA_PATH -and (Test-Path "$env:CUDA_PATH\bin\nvcc.exe")

$lista = @()
if ($Backends -eq "auto") {
    if ($cudaOk) { $lista += "cuda" }
    elseif ($hayNvidia) {
        Write-Host "💡 Tienes NVIDIA: con el CUDA Toolkit (12.8+ para las RTX 50) irá más rápido:  winget install Nvidia.CUDA" -ForegroundColor Yellow
    }
    if (-not (VulkanSdk) -and ($hayAmd -or $hayIntel -or ($hayNvidia -and -not $cudaOk))) {
        if (Pregunta "Vulkan hace funcionar tu gráfica ($($gpus -join ', ')). ¿Instalar el Vulkan SDK con winget?") {
            winget install --id KhronosGroup.VulkanSDK -e --accept-package-agreements --accept-source-agreements
            $env:VULKAN_SDK = [Environment]::GetEnvironmentVariable("VULKAN_SDK", "Machine")
        }
    }
    if (VulkanSdk) { $lista += "vulkan" }
} else {
    $lista = $Backends.ToLower().Split(",") | ForEach-Object { $_.Trim() } | Where-Object { $_ }
}
if (VulkanSdk) { $env:VULKAN_SDK = VulkanSdk }

$flags = @("-DCMAKE_BUILD_TYPE=Release")
if ($Nativo) { $flags += "-DCECE_UNIVERSAL=OFF"; $flags += "-DGGML_NATIVE=ON" } else { $flags += "-DCECE_UNIVERSAL=ON" }
if ($lista -contains "cuda") {
    if (-not $cudaOk) { Falta "el CUDA Toolkit" "winget install Nvidia.CUDA (12.8 o más nuevo para las RTX 50)" }
    $flags += "-DGGML_CUDA=ON"   # sin arquitectura fija: RTX 20, 30, 40 y 50
}
if ($lista -contains "vulkan") {
    if (-not (VulkanSdk)) { Falta "el Vulkan SDK" "winget install KhronosGroup.VulkanSDK" }
    $flags += "-DGGML_VULKAN=ON"
}
if ($env:CECE_LLAMA_TAG) { $flags += "-DCECE_LLAMA_TAG=$env:CECE_LLAMA_TAG" }
if (-not ($lista | Where-Object { $_ -in @("cuda", "vulkan", "hip", "sycl") })) {
    Write-Host "⚠ Sin ningún backend de GPU: el motor solo usará la CPU." -ForegroundColor Yellow
}

Write-Host "👨‍🍳 Compilando cece-local-ai-run ($([string]::Join(', ', ($lista + 'cpu')))). La primera vez descarga llama.cpp y tarda bastante…"
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 @flags
if ($LASTEXITCODE -ne 0) { exit 1 }
cmake --build build --config Release -j
if ($LASTEXITCODE -ne 0) { exit 1 }
$bin = "build\bin\Release"
$ggml = "build\_deps\llama_cpp-src\ggml"

# Backends extra que necesitan otro compilador: se compila solo su biblioteca y se pone junto al programa.
function BackendAparte($nombre, $cmakeFlags, $preparar) {
    if ($Nativo) { Write-Host "⚠ -$nombre solo en modo universal (sin -Nativo)" -ForegroundColor Yellow; return }
    if (-not (Get-Command ninja -ErrorAction SilentlyContinue)) { Falta "Ninja (para $nombre)" "winget install Ninja-build.Ninja" }
    $dir = "build-$nombre"
    # Un .bat temporal: cmd.exe y las comillas de PowerShell no se llevan bien.
    $bat = Join-Path $env:TEMP "cece-$nombre.bat"
    $lineas = @("@echo off", "$preparar", "cmake -S $ggml -B $dir -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON -DGGML_BACKEND_DL=ON -DGGML_NATIVE=OFF -DGGML_CPU=OFF $cmakeFlags || exit /b 1", "cmake --build $dir --target ggml-$nombre || exit /b 1")
    Set-Content -Path $bat -Value $lineas -Encoding ASCII
    cmd /c $bat
    if ($LASTEXITCODE -ne 0) { Write-Host "⚠ No se pudo compilar ggml-$nombre (sigue con el resto)" -ForegroundColor Yellow; return }
    Copy-Item "$dir\bin\ggml-$nombre.dll" $bin -Force
    Write-Host "✓ ggml-$nombre.dll añadido"
}
if ($lista -contains "hip") {
    if (-not $env:HIP_PATH) { Falta "el AMD HIP SDK" "https://www.amd.com/en/developer/resources/rocm-hub/hip-sdk.html" }
    $targets = "gfx1030;gfx1031;gfx1032;gfx1100;gfx1101;gfx1102;gfx1103;gfx1150;gfx1151;gfx1200;gfx1201"
    $vs = & $vswhere -latest -products * -property installationPath
    BackendAparte "hip" "-DCMAKE_C_COMPILER=`"$env:HIP_PATH\bin\clang.exe`" -DCMAKE_CXX_COMPILER=`"$env:HIP_PATH\bin\clang++.exe`" -DGGML_HIP=ON -DGPU_TARGETS=`"$targets`"" "call `"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul || exit /b 1"
}
if ($lista -contains "sycl") {
    $oneapi = if ($env:ONEAPI_ROOT) { $env:ONEAPI_ROOT } else { "${env:ProgramFiles(x86)}\Intel\oneAPI" }
    if (-not (Test-Path "$oneapi\setvars.bat")) { Falta "Intel oneAPI Base Toolkit" "winget install Intel.OneAPI.BaseToolkit" }
    BackendAparte "sycl" "-DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=icx -DGGML_SYCL=ON" "call `"$oneapi\setvars.bat`" intel64 >nul || exit /b 1"
}

# Instalar: el programa y todas sus bibliotecas en la misma carpeta.
$destino = Join-Path $env:LOCALAPPDATA "cece-local-ai\bin"
New-Item -ItemType Directory -Force -Path $destino | Out-Null
Copy-Item "$bin\*" $destino -Force -Recurse
if ($lista -contains "cuda") {
    # Las bibliotecas de CUDA al lado: así la carpeta funciona también en otro PC con NVIDIA sin el Toolkit.
    Get-ChildItem "$env:CUDA_PATH\bin" -Include "cudart64_*.dll", "cublas64_*.dll", "cublasLt64_*.dll" -Recurse |
        ForEach-Object { Copy-Item $_.FullName $destino -Force }
}
# Plugins para las IAs y carpeta de modelos (todos los modelos se guardan ahí)
$datos = Join-Path $env:LOCALAPPDATA "cece-local-ai"
New-Item -ItemType Directory -Force -Path (Join-Path $datos "modelos") | Out-Null
if (Test-Path "$PSScriptRoot\plugins") { Copy-Item "$PSScriptRoot\plugins" $datos -Recurse -Force }
Write-Host "✓ Instalado en $destino  ·  plugins: $datos\plugins  ·  modelos: $datos\modelos" -ForegroundColor Green

$path = [Environment]::GetEnvironmentVariable("Path", "User")
if (-not ($path -split ";" | Where-Object { $_ -eq $destino })) {
    if (Pregunta "¿Añadir $destino a tu PATH para usarlo desde cualquier terminal?") {
        [Environment]::SetEnvironmentVariable("Path", "$path;$destino", "User")
        Write-Host "  Listo. Abre una terminal nueva."
    }
}
& "$destino\cece-local-ai-run.exe" equipo
Write-Host "`n  Siguiente:  cece-local-ai-run instalar qwen3.6-35b-a3b   y luego   cece-local-ai-run chat"
