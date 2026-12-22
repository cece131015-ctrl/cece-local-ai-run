# Compila e instala cece-local-ai-run en Windows, para cualquier gráfica.
#
#   .\instalar.ps1                    detecta lo que hay: CUDA (NVIDIA) y/o Vulkan (NVIDIA, AMD, Intel)
#   .\instalar.ps1 -Backends cuda,vulkan    (elige: cuda o vulkan con NVIDIA; nvdriver es solo para Linux)
#   .\instalar.ps1 -Backends vulkan,hip      + ROCm para Radeon (necesita el AMD HIP SDK y Ninja)  [experimental]
#   .\instalar.ps1 -Backends vulkan,sycl     + SYCL para Intel Arc (necesita Intel oneAPI y Ninja)  [experimental]
#   .\instalar.ps1 -Nativo                   solo para este PC (compila más rápido, no sirve en otros equipos)
#   .\instalar.ps1 -SinCuda                  con una NVIDIA, no instalar el CUDA Toolkit (sigue con Vulkan)
#
# Si Windows no te deja ejecutar scripts, lánzalo con instalar.bat (o con: powershell -ExecutionPolicy Bypass -File instalar.ps1).
#
# Instala solo lo que falte, sin preguntar: Git, Visual Studio 2022 Build Tools (C++), CMake y el Vulkan SDK.
# Si ya estaban, los pone al día (con winget) y también el código de cece-local-ai-run: volver a lanzarlo actualiza todo.
# Para no actualizar nada:  $env:CECE_SIN_ACTUALIZAR = "1"   (en CI tampoco se actualiza).  llama.cpp sigue en su versión
# fijada (el motor mixto lee su memoria y depende de ella).
# El resultado es universal: un programa y una biblioteca por backend y por tipo de CPU; al arrancar carga los que
# este equipo puede usar.
param([string]$Backends = "auto", [switch]$Nativo, [switch]$SinCuda)
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot
try { [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12 } catch {}
$ProgressPreference = "SilentlyContinue"   # sin barras de progreso: descargar y descomprimir va mucho más rápido

# 💪 Windows en ARM (Snapdragon y otros arm64): se compila para ARM64 con las herramientas ARM64 de Visual Studio.
$esArm = ($env:PROCESSOR_ARCHITECTURE -eq "ARM64") -or ($env:PROCESSOR_ARCHITEW6432 -eq "ARM64")
$plataforma = if ($esArm) { "ARM64" } else { "x64" }
$componenteVc = if ($esArm) { "Microsoft.VisualStudio.Component.VC.Tools.ARM64" } else { "Microsoft.VisualStudio.Component.VC.Tools.x86.x64" }

function Falta($que, $como) { Write-Host "✗ Falta $que. $como" -ForegroundColor Red; exit 1 }
function Pregunta($q) {
    # Sin teclado (tareas automáticas, CI) o con CECE_SI=1 se responde que sí en vez de quedarse esperando.
    if ($env:CECE_SI -or [Console]::IsInputRedirected) { Write-Host "$q [S/n] s"; return $true }
    $r = Read-Host "$q [S/n]"; return ($r -eq "" -or $r -match "^[sSyY]")
}
function Ejecutar {
    # Ejecuta un programa (git, cmake...) sin que lo que escribe por stderr se convierta en un error que corte el
    # script: pasa en PowerShell ISE, en la terminal de VS Code y en tareas automáticas.  El código queda en $LASTEXITCODE.
    $prog = $args[0]
    $resto = @($args | Select-Object -Skip 1)
    $antes = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try { & $prog @resto 2>&1 | ForEach-Object { $l = "$_"; if ($l -eq 'System.Management.Automation.RemoteException') { '' } else { $l } } | Out-Host } finally { $ErrorActionPreference = $antes }
}
function Paso($texto) { Write-Host "⬇  $texto" -ForegroundColor Yellow }
function Bien($texto) { Write-Host "✓ $texto" -ForegroundColor Green }
function Existe($nombre) { return [bool](Get-Command $nombre -ErrorAction SilentlyContinue) }
function RecargarPath {
    # Lo que acaba de instalar winget está en el PATH del sistema, pero no en el de esta ventana: se añade AL FINAL lo que
    # falte, sin cambiar el orden de ahora (si no, un programa viejo del sistema, como el CMake de Strawberry Perl, taparía
    # al que ya se eligió).
    $ya = @($env:Path -split ";" | Where-Object { $_ } | ForEach-Object { $_.TrimEnd("\") })
    $todas = [Environment]::GetEnvironmentVariable("Path", "Machine") + ";" + [Environment]::GetEnvironmentVariable("Path", "User")
    $nuevas = @($todas -split ";" | Where-Object { $_ -and ($ya -notcontains $_.TrimEnd("\")) } | Select-Object -Unique)
    if ($nuevas.Count) { $env:Path = $env:Path.TrimEnd(";") + ";" + ($nuevas -join ";") }
}
$script:binCMake = $null   # la carpeta del CMake elegido: va primera en el PATH al compilar
$herramientas = Join-Path $env:LOCALAPPDATA "cece-local-ai\herramientas"
$actualizar = -not ($env:CECE_SIN_ACTUALIZAR -or $env:CI -or $env:GITHUB_ACTIONS)

# ---------------------------------------------------------------- Poner al día lo que ya está instalado
function ActualizarWinget($id, $nombre) {
    # Solo lo que instaló (o reconoce) winget.  Si no hay nada nuevo, winget lo dice y se sigue.
    if (-not $actualizar -or -not (Existe winget)) { return }
    $antes = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        & winget list --id $id -e --accept-source-agreements *> $null
        if ($LASTEXITCODE -ne 0) { return }
        Write-Host "🔄 Buscando una versión nueva de $nombre…" -ForegroundColor DarkGray
        & winget upgrade --id $id -e --silent --accept-package-agreements --accept-source-agreements *> $null
        $c = $LASTEXITCODE
    } finally { $ErrorActionPreference = $antes }
    if ($c -eq 0) { Bien "$nombre actualizado." }
    elseif ($c -eq -1978335189) { Bien "$nombre ya está al día." }   # APPINSTALLER_CLI_ERROR_UPDATE_NOT_APPLICABLE
    else { Write-Host "  (no pude actualizar $nombre ahora, código ${c}: sigo con el que hay)" -ForegroundColor DarkGray }
}
function ActualizarCodigo {
    # Si esto es una copia de git en una rama (y sin cambios tuyos), se trae lo último y, si el instalador cambió, se
    # vuelve a lanzar el nuevo.  El instalador web ya trae el código: entonces no hace falta.
    if (-not $actualizar -or $env:CECE_CODIGO_AL_DIA -or -not (Test-Path ".git") -or -not (Existe git)) { return }
    $antes = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        & git rev-parse --abbrev-ref --symbolic-full-name "@{u}" *> $null
        if ($LASTEXITCODE -ne 0) { return }
        if (& git status --porcelain --untracked-files=no) { Write-Host "  (tienes cambios en el código: no lo actualizo)" -ForegroundColor DarkGray; return }
        $hash = (Get-FileHash $PSCommandPath).Hash
        Write-Host "🔄 Trayendo lo último de cece-local-ai-run…" -ForegroundColor DarkGray
        & git pull --ff-only *> $null
        if ($LASTEXITCODE -ne 0) { Write-Host "  (no pude actualizar el código: sigo con el que hay)" -ForegroundColor DarkGray; return }
    } finally { $ErrorActionPreference = $antes }
    $env:CECE_CODIGO_AL_DIA = "1"
    if ((Get-FileHash $PSCommandPath).Hash -ne $hash) {
        Bien "Código actualizado: sigo con el instalador nuevo."
        & $PSCommandPath @script:argumentos
        exit $LASTEXITCODE
    }
    Bien "Código al día."
}
$script:argumentos = @{}
if ($Backends -ne "auto") { $script:argumentos.Backends = $Backends }
if ($Nativo) { $script:argumentos.Nativo = $true }

# ---------------------------------------------------------------- Smart App Control
# Windows 11 puede traer activado "Control inteligente de aplicaciones" (Smart App Control).  En modo activado bloquea
# todo programa sin firmar que no conozca, y eso incluye cualquier programa compilado en este PC: la compilación falla
# con "MSB8066 ... código 4551" y cece-local-ai-run.exe no podría abrirse.  El instalador no lo toca: solo avisa.
function EstadoSmartAppControl {   # 0 desactivado · 1 activado (bloquea) · 2 evaluación (no bloquea) · -1 no existe
    try {
        $v = Get-ItemPropertyValue -Path "HKLM:\SYSTEM\CurrentControlSet\Control\CI\Policy" -Name "VerifiedAndReputablePolicyState" -ErrorAction Stop
        return [int]$v
    } catch { return -1 }
}
function ExplicarSmartAppControl {
    Write-Host ""
    Write-Host "✗ Smart App Control (Control inteligente de aplicaciones) de Windows está ACTIVADO." -ForegroundColor Red
    Write-Host "  Bloquea cualquier programa compilado en este PC (error 4551 / MSB8066), así que cece-local-ai-run no se puede"
    Write-Host "  compilar ni abrir mientras esté activado. Esto no lo arregla ningún instalador: es una protección de Windows."
    Write-Host "  Si decides desactivarlo: menú Inicio → busca «Control inteligente de aplicaciones» → Desactivado, y vuelve a lanzar"
    Write-Host "  el instalador. En Windows 11 recientes (24H2 compilación 26100.8116 o posterior) se puede volver a activar después;"
    Write-Host "  en los anteriores, volver a activarlo exige restablecer Windows."
    Write-Host ""
}
$sac = EstadoSmartAppControl
if ($sac -eq 1) { ExplicarSmartAppControl; exit 1 }
if ($sac -eq 2) { Write-Host "Smart App Control está en evaluación (no bloquea). Si Windows lo activa más adelante, bloqueará el programa." -ForegroundColor Yellow }
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"

# ---------------------------------------------------------------- Git
function ConseguirGit {
    if (Existe git) { Bien "Git ya instalado."; ActualizarWinget "Git.Git" "Git"; return }
    foreach ($g in @("$env:ProgramFiles\Git\cmd", "${env:ProgramFiles(x86)}\Git\cmd", "$env:LOCALAPPDATA\Programs\Git\cmd")) {
        if (Test-Path (Join-Path $g "git.exe")) { $env:Path = "$g;$env:Path"; Bien "Git encontrado en $g."; return }
    }
    if (Existe winget) {
        Paso "Falta Git: lo instalo con winget (acepta el aviso de administrador si sale)…"
        Ejecutar winget install --id Git.Git -e --silent --accept-package-agreements --accept-source-agreements
        RecargarPath
        $g = Join-Path $env:ProgramFiles "Git\cmd"
        if (Test-Path (Join-Path $g "git.exe")) { $env:Path = "$g;$env:Path" }
        if (Existe git) { Bien "Git instalado."; return }
    }
    # Sin winget (o si falló): Git portátil, sin administrador
    $dir = Join-Path $herramientas "mingit"
    if (-not (Test-Path (Join-Path $dir "cmd\git.exe"))) {
        Paso "Descargando Git portátil (~50 MB)…"
        New-Item -ItemType Directory -Force -Path $dir | Out-Null
        $zip = Join-Path $herramientas "mingit.zip"
        try {
            Invoke-WebRequest -UseBasicParsing -Uri "https://github.com/git-for-windows/git/releases/download/v2.47.1.windows.1/MinGit-2.47.1-64-bit.zip" -OutFile $zip
            Expand-Archive -Force -Path $zip -DestinationPath $dir
        } catch { Falta "Git" "No pude descargarlo ($($_.Exception.Message)). Instálalo a mano: https://git-scm.com/download/win" }
        Remove-Item $zip -ErrorAction SilentlyContinue
    }
    $env:Path = "$dir\cmd;$env:Path"
    if (-not (Existe git)) { Falta "Git" "La descarga no dejó git.exe en $dir\cmd. Instálalo a mano: https://git-scm.com/download/win" }
    Bien "Git portátil listo."
}

# ---------------------------------------------------------------- Visual Studio Build Tools (C++)
function RutaVs {   # carpeta de un Visual Studio que tenga las herramientas de C++ (o nada)
    if (-not (Test-Path $vswhere)) { return $null }
    $r = & $vswhere -latest -products * -requires $componenteVc -property installationPath
    if ($r) { return @($r)[0] }
    return $null
}
function ConseguirVs {
    if (RutaVs) {
        Bien "Visual Studio con C++ ya instalado."
        ActualizarWinget "Microsoft.VisualStudio.2022.BuildTools" "Visual Studio 2022 Build Tools (si hay versión nueva, tarda)"
        return
    }
    Paso "Falta Visual Studio 2022 Build Tools con C++ (~6 GB, tarda bastante). Acepta el aviso de administrador…"
    $opciones = "--add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --passive --norestart --wait"
    if ($esArm) { $opciones = "--add Microsoft.VisualStudio.Workload.VCTools --add Microsoft.VisualStudio.Component.VC.Tools.ARM64 --includeRecommended --passive --norestart --wait" }
    # El instalador oficial sirve tanto si no hay nada como si Visual Studio ya está pero sin C++ (winget, en ese caso,
    # dice "ya instalado" y no añade el componente).
    try {
        New-Item -ItemType Directory -Force -Path $herramientas | Out-Null
        $exe = Join-Path $herramientas "vs_BuildTools.exe"
        Invoke-WebRequest -UseBasicParsing -Uri "https://aka.ms/vs/17/release/vs_BuildTools.exe" -OutFile $exe
        $p = Start-Process -FilePath $exe -ArgumentList $opciones -Verb RunAs -Wait -PassThru
        Write-Host "  (instalador terminado, código $($p.ExitCode))"
    } catch {
        Write-Host "  No pude usar el instalador directo ($($_.Exception.Message))." -ForegroundColor Yellow
        if (Existe winget) {
            Paso "Pruebo con winget…"
            Ejecutar winget install --id Microsoft.VisualStudio.2022.BuildTools -e --accept-package-agreements --accept-source-agreements --override $opciones
        }
    }
    if (-not (RutaVs)) { Falta "Visual Studio 2022 Build Tools con C++" "La instalación no terminó (si pidió reiniciar, reinicia y vuelve a lanzar el instalador). A mano: https://visualstudio.microsoft.com/visual-cpp-build-tools/ → 'Desarrollo para el escritorio con C++'." }
    Bien "Visual Studio Build Tools instalado."
}

# ---------------------------------------------------------------- CMake (el proyecto pide 3.18 o más nuevo)
function GeneradoresVs {   # generadores de CMake de los Visual Studio con C++ instalados, del más nuevo al más viejo
    $nombres = @{ 18 = "Visual Studio 18 2026"; 17 = "Visual Studio 17 2022"; 16 = "Visual Studio 16 2019" }
    $r = @()
    if (Test-Path $vswhere) {
        $vers = @(& $vswhere -products * -requires $componenteVc -property installationVersion)
        foreach ($m in @($vers | ForEach-Object { [int](("$_" -split "\.")[0]) } | Sort-Object -Descending -Unique)) {
            if ($nombres.ContainsKey($m)) { $r += $nombres[$m] }
        }
    }
    return $r
}
function GeneradorConocido {   # el Visual Studio más nuevo que conoce el CMake de ahora (o nada)
    if (-not (Existe cmake)) { return $null }
    $ayuda = (& cmake --help) -join "`n"
    foreach ($g in (GeneradoresVs)) { if ($ayuda -match [regex]::Escape($g)) { return $g } }
    return $null
}
function CMakeValido {   # versión 3.18 o más nueva y que conozca el Visual Studio instalado
    if (-not (Existe cmake)) { return $false }
    $t = (& cmake --version | Select-Object -First 1)
    if ($t -match "(\d+)\.(\d+)") {
        if (-not ([int]$Matches[1] -gt 3 -or ([int]$Matches[1] -eq 3 -and [int]$Matches[2] -ge 18))) { return $false }
    }
    if (-not (GeneradorConocido)) { return $false }
    $script:binCMake = Split-Path (Get-Command cmake).Source
    return $true
}
function ConseguirCMake {
    # 1) ¿Ya hay uno válido? Entonces se salta todo este paso (y se pone al día con winget).  Si el que deja winget no
    #    sirve o no está en el PATH (pasa al cambiar de versión), se vuelve al de antes o se busca otro: nunca se para aquí.
    if (CMakeValido) {
        Bien "CMake ya instalado: se usa ese."
        $antes = Split-Path (Get-Command cmake).Source
        ActualizarWinget "Kitware.CMake" "CMake"
        RecargarPath
        if (CMakeValido) { return }
        if (Test-Path (Join-Path $antes "cmake.exe")) { $env:Path = "$antes;$env:Path"; if (CMakeValido) { return } }
        Write-Host "  (el CMake recién puesto al día no conoce tu Visual Studio aquí: busco otro)" -ForegroundColor DarkGray
    }
    $candidatos = @((Join-Path $env:ProgramFiles "CMake\bin"))
    $vs = RutaVs
    if ($vs) { $candidatos += (Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin") }
    foreach ($c in $candidatos) {
        if (Test-Path (Join-Path $c "cmake.exe")) {
            $env:Path = "$c;$env:Path"
            if (CMakeValido) { Bien "CMake encontrado en $c."; return }
        }
    }
    # 2) No hay: se descarga lo necesario (CMake portátil, sin administrador ni winget) y se usa en esta instalación.
    $dir = $herramientas
    $sufijo = if ($esArm) { "windows-arm64" } else { "windows-x86_64" }
    $bin = Join-Path $dir "cmake-4.2.1-$sufijo\bin"   # 4.2 ya conoce Visual Studio 2026
    if (-not (Test-Path (Join-Path $bin "cmake.exe"))) {
        Paso "No hay CMake: descargando lo necesario (~40 MB)…"
        New-Item -ItemType Directory -Force -Path $dir | Out-Null
        $zip = Join-Path $dir "cmake.zip"
        try {
            Invoke-WebRequest -UseBasicParsing -Uri "https://github.com/Kitware/CMake/releases/download/v4.2.1/cmake-4.2.1-$sufijo.zip" -OutFile $zip
            Expand-Archive -Force -Path $zip -DestinationPath $dir
        } catch { Falta "CMake" "No pude descargarlo ($($_.Exception.Message)). Instálalo a mano: winget install Kitware.CMake" }
        Remove-Item $zip -ErrorAction SilentlyContinue
    }
    if (-not (Test-Path (Join-Path $bin "cmake.exe"))) { Falta "CMake" "La descarga no dejó cmake.exe en $bin" }
    $env:Path = "$bin;$env:Path"
    if (-not (CMakeValido)) { Falta "un CMake que conozca tu Visual Studio" "Instala uno nuevo: winget install Kitware.CMake" }
    Bien "CMake listo en $bin"
}

# 🦀 Rust (opcional): Magnitude (el motor que reparte el modelo entre la gráfica, la RAM y el SSD) va en Rust, y los
# turnos de la gráfica y la RAM también si hay cargo (si no, en C++: hacen lo mismo).
function ConseguirRust {
    RecargarPath
    $cargo = Join-Path $env:USERPROFILE ".cargo\bin"
    if ((Test-Path "$cargo\cargo.exe") -and -not (Existe cargo)) { $env:Path = "$cargo;$env:Path" }
    if (Existe cargo) {
        ActualizarWinget "Rustlang.Rustup" "Rust (rustup)"
        Bien "Rust: $((& cargo --version) 2>$null)"
        return
    }
    if (-not (Existe winget)) { Write-Host "  (sin Rust no hay Magnitude y los turnos de la gráfica y la RAM van en C++; para Rust instala rustup desde https://rustup.rs)" -ForegroundColor DarkGray; return }
    if (-not (Pregunta "¿Instalo Rust (rustup, de rust-lang.org) para compilar Magnitude (motor que usa tu gráfica sin el CUDA Toolkit) y los turnos de la gráfica y la RAM?")) { return }
    Paso "Instalando Rust con winget…"
    Ejecutar winget install --id Rustlang.Rustup -e --silent --accept-package-agreements --accept-source-agreements
    RecargarPath
    if ((Test-Path "$cargo\cargo.exe") -and -not (Existe cargo)) { $env:Path = "$cargo;$env:Path" }
    if (Existe rustup) { Ejecutar rustup default stable-msvc }
    if (Existe cargo) { Bien "Rust instalado" } else { Write-Host "⚠ No pude instalar Rust: los turnos van en C++." -ForegroundColor Yellow }
}

ConseguirGit
ActualizarCodigo
ConseguirVs
ConseguirCMake
ConseguirRust
if (-not (Existe curl.exe)) { Falta "curl" "Viene con Windows 10/11; actualiza Windows." }

# Generador de CMake: el Visual Studio con C++ más nuevo que conozca este CMake
if ($script:binCMake) { $env:Path = "$($script:binCMake);$env:Path" }
$generador = GeneradorConocido
if (-not $generador) {
    $c = Get-Command cmake -ErrorAction SilentlyContinue
    Falta "un CMake que conozca tu Visual Studio" ("Actualízalo: winget upgrade Kitware.CMake  (ahora: " + $(if ($c) { "$($c.Source), $((& cmake --version | Select-Object -First 1))" } else { "ninguno en el PATH" }) + "; Visual Studio: " + ((GeneradoresVs) -join ", ") + ")")
}
Bien "Compilador: $generador"

# ¿Qué gráficas hay?
$gpus = @()
try { $gpus = @(Get-CimInstance Win32_VideoController | ForEach-Object { $_.Name }) } catch {}
$hayNvidia = $gpus | Where-Object { $_ -match "NVIDIA|GeForce|RTX|Quadro" }
$hayAmd = $gpus | Where-Object { $_ -match "AMD|Radeon" }
$hayIntel = $gpus | Where-Object { $_ -match "Intel.*Arc|Arc\(TM\)|Intel.*Graphics" }
Write-Host "Gráficas: $($gpus -join ' · ')"

function VulkanSdk {
    if ($env:VULKAN_SDK) { return $env:VULKAN_SDK }
    return [Environment]::GetEnvironmentVariable("VULKAN_SDK", "Machine")
}
function ConseguirVulkan {   # $true si hay Vulkan SDK (lo instala con winget si falta)
    if (VulkanSdk) { return $true }
    if (-not (Existe winget)) { return $false }
    Paso "Vulkan hace funcionar tu gráfica ($($gpus -join ', ')): instalo el Vulkan SDK con winget (acepta el aviso de administrador)…"
    Ejecutar winget install --id KhronosGroup.VulkanSDK -e --silent --accept-package-agreements --accept-source-agreements
    $v = [Environment]::GetEnvironmentVariable("VULKAN_SDK", "Machine")
    if ($v) { $env:VULKAN_SDK = $v }
    return [bool](VulkanSdk)
}
function CudaPath {
    if ($env:CUDA_PATH -and (Test-Path "$env:CUDA_PATH\bin\nvcc.exe")) { return $env:CUDA_PATH }
    $m = [Environment]::GetEnvironmentVariable("CUDA_PATH", "Machine")
    if ($m -and (Test-Path "$m\bin\nvcc.exe")) { $env:CUDA_PATH = $m; return $m }
    return $null
}
$cudaOk = [bool](CudaPath)
# ⚡ Con una NVIDIA, CUDA: llama.cpp y ik_llama.cpp usan la gráfica (ik_llama.cpp no tiene Vulkan).  Se instala con winget
# (unos 3 GB; acepta el aviso de administrador).  -SinCuda o CECE_SIN_CUDA=1 para no instalarlo.
if ($hayNvidia -and -not $esArm -and -not $cudaOk -and $Backends -eq "auto" -and -not $SinCuda -and -not $env:CECE_SIN_CUDA -and -not $env:CI -and (Existe winget)) {
    if (Pregunta "Tu NVIDIA irá mucho más rápida con CUDA (ik_llama.cpp la usa solo con CUDA). ¿Instalo el CUDA Toolkit con winget (unos 3 GB)?") {
        Paso "Instalando el CUDA Toolkit con winget (tarda; acepta el aviso de administrador)…"
        Ejecutar winget install --id Nvidia.CUDA -e --silent --accept-package-agreements --accept-source-agreements
        $cudaOk = [bool](CudaPath)
        if ($cudaOk) { Bien "CUDA Toolkit listo ($env:CUDA_PATH)" }
        else { Write-Host "⚠ No se pudo instalar el CUDA Toolkit: sigo con Vulkan." -ForegroundColor Yellow }
    }
}

$lista = @()
if ($esArm) { Write-Host "💪 Windows en ARM (arm64): compilo para ARM64 (CPU; Vulkan si ya tienes el Vulkan SDK)." -ForegroundColor Cyan }
if ($Backends -eq "auto" -and $esArm) {
    if (VulkanSdk) { $lista += "vulkan" }   # (CUDA no existe en ARM; el Vulkan SDK de ARM64 no se instala solo)
} elseif ($Backends -eq "auto") {
    if ($cudaOk) { $lista += "cuda" }
    elseif ($hayNvidia) {
        Write-Host "Consejo: con el CUDA Toolkit (12.8+ para las RTX 50) irá más rápido:  winget install Nvidia.CUDA" -ForegroundColor Yellow
    }
    if (-not (VulkanSdk) -and ($hayAmd -or $hayIntel -or ($hayNvidia -and -not $cudaOk))) {
        if (-not (ConseguirVulkan)) { Write-Host "⚠ No pude instalar el Vulkan SDK: sigo sin él (solo CPU)." -ForegroundColor Yellow }
    }
    if (VulkanSdk) { $lista += "vulkan" }
} else {
    $lista = @($Backends.ToLower().Split(",") | ForEach-Object { $_.Trim() } | Where-Object { $_ })
    if ($lista -contains "nvdriver") {   # (nvdriver es un driver del núcleo de Linux: aquí, CUDA)
        Write-Host "⚠ nvdriver solo existe en Linux: en Windows uso CUDA." -ForegroundColor Yellow
        $lista = @($lista | ForEach-Object { if ($_ -eq "nvdriver") { "cuda" } else { $_ } } | Select-Object -Unique)
    }
}
if (VulkanSdk) {
    ActualizarWinget "KhronosGroup.VulkanSDK" "Vulkan SDK"
    # Una versión nueva del SDK cambia de carpeta: se toma la del sistema.
    $v = [Environment]::GetEnvironmentVariable("VULKAN_SDK", "Machine")
    if ($v -and (Test-Path $v)) { $env:VULKAN_SDK = $v } else { $env:VULKAN_SDK = VulkanSdk }
}

$flags = @("-DCMAKE_BUILD_TYPE=Release")
if ($Nativo) { $flags += "-DCECE_UNIVERSAL=OFF"; $flags += "-DGGML_NATIVE=ON" } else { $flags += "-DCECE_UNIVERSAL=ON" }
if ($lista -contains "cuda") {
    if (-not $cudaOk) { Falta "el CUDA Toolkit" "winget install Nvidia.CUDA (12.8 o más nuevo para las RTX 50)" }
    $flags += "-DGGML_CUDA=ON"   # sin arquitectura fija: RTX 20, 30, 40 y 50
}
if ($lista -contains "vulkan") {
    if (-not (ConseguirVulkan)) { Falta "el Vulkan SDK" "winget install KhronosGroup.VulkanSDK" }
    $env:VULKAN_SDK = VulkanSdk
    $flags += "-DGGML_VULKAN=ON"
}
if ($env:CECE_LLAMA_TAG) { $flags += "-DCECE_LLAMA_TAG=$env:CECE_LLAMA_TAG" }
if (-not ($lista | Where-Object { $_ -in @("cuda", "vulkan", "hip", "sycl") })) {
    Write-Host "⚠ Sin ningún backend de GPU: el motor solo usará la CPU." -ForegroundColor Yellow
}

# Si la carpeta build se creó con otro generador (otra versión de Visual Studio), CMake se negaría: se rehace.
$cache = "build\CMakeCache.txt"
if (Test-Path $cache) {
    $g = Select-String -Path $cache -Pattern '^CMAKE_GENERATOR:INTERNAL=(.*)$' | ForEach-Object { $_.Matches[0].Groups[1].Value } | Select-Object -First 1
    if ($g -and $g -ne $generador) {
        Write-Host "⚠ La carpeta build usa otro generador ($g): la rehago." -ForegroundColor Yellow
        Remove-Item -Recurse -Force build
    }
}

Write-Host "Compilando cece-local-ai-run ($([string]::Join(', ', (@($lista | Where-Object { $_ -ne 'cpu' }) + 'cpu')))). La primera vez descarga llama.cpp y tarda bastante…" -ForegroundColor Cyan
Ejecutar cmake -S . -B build -G $generador -A $plataforma @flags
if ($LASTEXITCODE -ne 0) { Falta "que CMake configure el proyecto" "Mira el error de arriba. Si habla de rutas demasiado largas, instala en una carpeta más corta (ej. C:\cece)." }

# La compilación se guarda en un registro, para poder ver el error de verdad (el resumen de MSBuild, "MSB8066 ... código N",
# solo dice que algo falló).  Si falla, se reintenta una vez (a veces un antivirus bloquea un programa recién creado) y, si
# lo que falla es Vulkan, se termina la instalación sin él para que el programa funcione con la CPU.
$registro = Join-Path $env:LOCALAPPDATA "cece-local-ai\compilacion.log"
New-Item -ItemType Directory -Force -Path (Split-Path $registro) | Out-Null
Remove-Item $registro -ErrorAction SilentlyContinue
function Compilar {
    $antes = $ErrorActionPreference
    $ErrorActionPreference = "Continue"   # cmake escribe avisos por stderr y no deben cortar el script
    cmake --build build --config Release -j 2>&1 | ForEach-Object { $l = "$_"; if ($l -eq 'System.Management.Automation.RemoteException') { '' } else { $l } } | Tee-Object -FilePath $registro -Append | Out-Host
    $codigo = $LASTEXITCODE
    $ErrorActionPreference = $antes
    return $codigo
}
function BloqueoDeWindows {   # ¿una política de control de aplicaciones bloqueó un programa recién compilado?
    if (-not (Test-Path $registro)) { return $false }
    return [bool](Select-String -Path $registro -Pattern '\b4551\b|0x800711C7|Application Control|Control de aplicaciones' -Quiet)
}
function MostrarErrores {
    if (-not (Test-Path $registro)) { return }
    $lineas = @(Select-String -Path $registro -Pattern '\berror\b|FAILED|fatal' | ForEach-Object { $_.Line.Trim() } |
        Where-Object { $_ -notmatch 'MSB8066|MSB3073|MSB6006|0 Error' } | Select-Object -First 8)
    if ($lineas.Count -gt 0) {
        Write-Host "Primeros errores del registro:" -ForegroundColor Yellow
        foreach ($l in $lineas) { Write-Host ("  " + $(if ($l.Length -gt 220) { $l.Substring(0, 220) + "…" } else { $l })) }
    }
    Write-Host "Registro completo: $registro" -ForegroundColor Yellow
}
$codigo = Compilar
if ($codigo -ne 0) {
    Write-Host "⚠ La compilación falló. Reintento una vez (continúa por donde iba)…" -ForegroundColor Yellow
    $codigo = Compilar
}
if ($codigo -ne 0 -and (BloqueoDeWindows)) {
    # Sin Vulkan tampoco serviría: Windows bloquearía igual el programa al abrirlo.
    if ((EstadoSmartAppControl) -eq 1) { ExplicarSmartAppControl }
    else { Write-Host "✗ Una política de control de aplicaciones de Windows (Smart App Control o la de tu empresa) bloqueó un programa recién compilado (error 4551)." -ForegroundColor Red }
    Write-Host "Registro completo: $registro" -ForegroundColor Yellow
    exit 1
}
if ($codigo -ne 0 -and $Backends -eq "auto" -and ($lista -contains "vulkan")) {
    MostrarErrores
    Write-Host "⚠ No se pudo compilar la parte de Vulkan. Termino la instalación sin Vulkan (solo CPU)." -ForegroundColor Yellow
    Write-Host "  Para usar la gráfica: si el registro dice que un programa se cerró o se bloqueó, añade %LOCALAPPDATA%\cece-local-ai a las exclusiones de tu antivirus," -ForegroundColor Yellow
    Write-Host "  o con una NVIDIA instala el CUDA Toolkit (winget install Nvidia.CUDA) y vuelve a lanzar el instalador." -ForegroundColor Yellow
    $lista = @($lista | Where-Object { $_ -ne "vulkan" })
    $flags = @($flags | Where-Object { $_ -ne "-DGGML_VULKAN=ON" }) + "-DGGML_VULKAN=OFF"
    Ejecutar cmake -S . -B build -G $generador -A $plataforma @flags
    if ($LASTEXITCODE -ne 0) { Falta "que CMake configure el proyecto sin Vulkan" "Mira el error de arriba." }
    $codigo = Compilar
}
if ($codigo -ne 0) {
    MostrarErrores
    Falta "que la compilación termine" "Mira los errores de arriba (o el registro) y, si el programa se cerró o se bloqueó, prueba con el antivirus en pausa o con la carpeta %LOCALAPPDATA%\cece-local-ai excluida."
}
$bin = "build\bin\Release"
$ggml = "build\_deps\llama_cpp-src\ggml"
if (-not (Test-Path "$bin\cece-local-ai-run.exe")) { Falta "cece-local-ai-run.exe" "La compilación terminó pero no está en $bin." }

# 🔀 Lector ik_llama.cpp: lee el prompt más rápido en la CPU y el motor propio escribe.  Es una biblioteca aparte: si no
# se puede compilar, el programa lee con llama.cpp como antes.
Write-Host "Compilando el lector ik_llama.cpp (lee el prompt; la primera vez descarga ik_llama.cpp y tarda)…" -ForegroundColor Cyan
$antes = $ErrorActionPreference
$ErrorActionPreference = "Continue"
cmake --build build --config Release --target cece-ik -j 2>&1 | ForEach-Object { $l = "$_"; if ($l -eq 'System.Management.Automation.RemoteException') { '' } else { $l } } | Tee-Object -FilePath $registro -Append | Out-Host
$codigoIk = $LASTEXITCODE
$ErrorActionPreference = $antes
if ($codigoIk -eq 0 -and (Test-Path "$bin\cece_ik.dll")) { Bien "Lector ik_llama.cpp listo (cece_ik.dll)" }
else { Write-Host "⚠ No se pudo compilar el lector ik_llama.cpp: el prompt lo leerá llama.cpp (registro: $registro)" -ForegroundColor Yellow }

# ⚡ ik_llama.cpp entero (su servidor): ejecuta los modelos que el motor propio aún no sabe, en vez de llama.cpp.
Write-Host "Compilando ik_llama.cpp entero (motor de los modelos que el propio aún no sabe ejecutar; tarda)…" -ForegroundColor Cyan
$antes = $ErrorActionPreference
$ErrorActionPreference = "Continue"
cmake --build build --config Release --target cece-ik-servidor -j 2>&1 | ForEach-Object { $l = "$_"; if ($l -eq 'System.Management.Automation.RemoteException') { '' } else { $l } } | Tee-Object -FilePath $registro -Append | Out-Host
$codigoIkS = $LASTEXITCODE
$ErrorActionPreference = $antes
if ($codigoIkS -eq 0 -and (Test-Path "$bin\cece-ik-servidor.exe")) { Bien "ik_llama.cpp entero listo (cece-ik-servidor.exe)" }
else { Write-Host "⚠ No se pudo compilar ik_llama.cpp entero: esos modelos los ejecutará llama.cpp (registro: $registro)" -ForegroundColor Yellow }

# 🌋 Magnitude (github.com/magnitudedev/magnitude, Apache 2.0): su motor en Rust.  Reparte el modelo entre la gráfica,
# la RAM y el SSD, deja la tabla Engram de Qwen4 y DeepSeek V4.1 en el SSD y usa la NVIDIA sin el CUDA Toolkit.
RecargarPath
$cargoDir = Join-Path $env:USERPROFILE ".cargo\bin"
if ((Test-Path "$cargoDir\cargo.exe") -and -not (Existe cargo)) { $env:Path = "$cargoDir;$env:Path" }
if ($env:CECE_SIN_MAGNITUDE) {
    Write-Host "  (CECE_SIN_MAGNITUDE: sin Magnitude)" -ForegroundColor DarkGray
} elseif (Existe cargo) {
    Write-Host "Compilando Magnitude (reparte el modelo entre gráfica, RAM y SSD; la primera vez tarda)…" -ForegroundColor Cyan
    $antes = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    cmake --build build --config Release --target cece-magnitude 2>&1 | ForEach-Object { $l = "$_"; if ($l -eq 'System.Management.Automation.RemoteException') { '' } else { $l } } | Tee-Object -FilePath $registro -Append | Out-Host
    $codigoMag = $LASTEXITCODE
    $ErrorActionPreference = $antes
    if ($codigoMag -eq 0 -and (Test-Path "$bin\cece-magnitude.exe")) { Bien "Magnitude listo (cece-magnitude.exe)" }
    else { Write-Host "⚠ No se pudo compilar Magnitude: esos modelos los ejecutará ik_llama.cpp (registro: $registro)" -ForegroundColor Yellow }
} else {
    Write-Host "  (sin Rust no hay Magnitude: los modelos que él ejecutaría los ejecuta ik_llama.cpp)" -ForegroundColor DarkGray
}

# Backends extra que necesitan otro compilador: se compila solo su biblioteca y se pone junto al programa.
function BackendAparte($nombre, $cmakeFlags, $preparar) {
    if ($Nativo) { Write-Host "⚠ -$nombre solo en modo universal (sin -Nativo)" -ForegroundColor Yellow; return }
    if (-not (Existe ninja)) { Falta "Ninja (para $nombre)" "winget install Ninja-build.Ninja" }
    $dir = "build-$nombre"
    # Un .bat temporal: cmd.exe y las comillas de PowerShell no se llevan bien.
    $bat = Join-Path $env:TEMP "cece-$nombre.bat"
    $lineas = @("@echo off", "$preparar", "cmake -S $ggml -B $dir -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON -DGGML_BACKEND_DL=ON -DGGML_NATIVE=OFF -DGGML_CPU=OFF $cmakeFlags || exit /b 1", "cmake --build $dir --target ggml-$nombre || exit /b 1")
    Set-Content -Path $bat -Value $lineas -Encoding ASCII
    Ejecutar cmd /c $bat
    if ($LASTEXITCODE -ne 0) { Write-Host "⚠ No se pudo compilar ggml-$nombre (sigue con el resto)" -ForegroundColor Yellow; return }
    Copy-Item "$dir\bin\ggml-$nombre.dll" $bin -Force
    Bien "ggml-$nombre.dll añadido"
}
if ($lista -contains "hip") {
    if (-not $env:HIP_PATH) { Falta "el AMD HIP SDK" "https://www.amd.com/en/developer/resources/rocm-hub/hip-sdk.html" }
    $targets = "gfx1030;gfx1031;gfx1032;gfx1100;gfx1101;gfx1102;gfx1103;gfx1150;gfx1151;gfx1200;gfx1201"
    $vs = RutaVs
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
# Si el programa aún se está cerrando (actualizar programa), se espera un poco antes de reemplazarlo.
# La app (cece-app.exe) se cierra sola si se lo pide el instalador: al salir para su motor de forma ordenada.
# (si estaba abierta, se vuelve a abrir al acabar: la app, el código y el panel quedan al día de una vez)
$appAbierta = [bool](Get-Process cece-app -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$destino\*" })
Get-Process cece-app -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$destino\*" } | ForEach-Object { $_.CloseMainWindow() | Out-Null }
foreach ($i in 1..20) { if (-not (Get-Process cece-local-ai-run, cece, cece-app, cece-ik-servidor, cece-magnitude -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$destino\*" })) { break }; Start-Sleep 1 }
try { Copy-Item "$bin\*" $destino -Force -Recurse }
catch { Falta "acceso a $destino" "Cierra cece-local-ai-run si está abierto y vuelve a lanzar el instalador. ($($_.Exception.Message))" }
# Alias corto: «cece» hace lo mismo que «cece-local-ai-run» (si ya hay otro programa llamado cece, no se pisa).
$otro = Get-Command cece -ErrorAction SilentlyContinue | Where-Object { $_.Source -and -not $_.Source.StartsWith($destino, [StringComparison]::OrdinalIgnoreCase) } | Select-Object -First 1
if ($otro) { Write-Host "  (ya hay otro «cece» en $($otro.Source): el alias corto no se crea)" -ForegroundColor DarkGray }
else {
    try { Copy-Item "$destino\cece-local-ai-run.exe" "$destino\cece.exe" -Force; Bien "Alias corto: cece (igual que cece-local-ai-run)" }
    catch { Write-Host "  (no pude crear el alias cece: $($_.Exception.Message))" -ForegroundColor DarkGray }
}
if ($lista -contains "cuda") {
    # Las bibliotecas de CUDA al lado: así la carpeta funciona también en otro PC con NVIDIA sin el Toolkit.
    Get-ChildItem "$env:CUDA_PATH\bin" -Include "cudart64_*.dll", "cublas64_*.dll", "cublasLt64_*.dll" -Recurse |
        ForEach-Object { Copy-Item $_.FullName $destino -Force }
}
# 🪟 La app: accesos directos «Cece» en el menú Inicio y en el escritorio.
if (Test-Path "$destino\cece-app.exe") {
    function AccesoDirecto($ruta) {
        $w = New-Object -ComObject WScript.Shell
        $a = $w.CreateShortcut($ruta)
        $a.TargetPath = "$destino\cece-app.exe"
        $a.WorkingDirectory = $destino
        $a.IconLocation = "$destino\cece-app.exe,0"
        $a.Description = "Cece: IA local (panel, chat, modelos y agentes)"
        $a.Save()
    }
    try {
        AccesoDirecto (Join-Path ([Environment]::GetFolderPath("Programs")) "Cece.lnk")
        $escritorio = Join-Path ([Environment]::GetFolderPath("Desktop")) "Cece.lnk"
        if ((Test-Path $escritorio) -or (Pregunta "¿Poner Cece (la app) en el escritorio?")) { AccesoDirecto $escritorio }
        Bien "App: Cece en el menú Inicio (cece-app.exe: el panel en su ventana, con el motor arrancado solo)"
    } catch { Write-Host "  (no pude crear los accesos directos de la app: $($_.Exception.Message))" -ForegroundColor DarkGray }
} else {
    Write-Host "  (sin la app cece-app.exe: hace falta bajar el SDK de WebView2 al compilar; el programa de terminal funciona igual)" -ForegroundColor DarkGray
}
# 🎬 ffmpeg: para los vídeos que crea el agente, la cámara y ver en el móvil películas en cualquier formato (convertidas
# al vuelo con la gráfica).  Con winget, sin preguntar; si ya está, se pone al día.
if (-not $env:CI) {
    if (Existe ffmpeg) { ActualizarWinget "Gyan.FFmpeg" "ffmpeg" }
    elseif (Existe winget) {
        Paso "Instalando ffmpeg con winget (vídeos del agente y películas en el móvil)…"
        Ejecutar winget install --id Gyan.FFmpeg -e --silent --accept-package-agreements --accept-source-agreements
        RecargarPath
        if (Existe ffmpeg) { Bien "ffmpeg listo" } else { Write-Host "  (ffmpeg se verá al abrir una terminal nueva)" -ForegroundColor DarkGray }
    }
}

# 📲 Cece para Android: la app del móvil (la publica GitHub en la versión «android-latest»).  El móvil la descarga desde
# Cece → 📱 Móvil.  Si no se puede bajar ahora, el móvil sigue funcionando con el navegador.
try {
    Invoke-WebRequest -UseBasicParsing -Uri "https://github.com/cece131015-ctrl/cece-local-ai-run/releases/download/android-latest/cece.apk" -OutFile "$destino\cece.apk.nuevo"
    Move-Item -Force "$destino\cece.apk.nuevo" "$destino\cece.apk"
    Bien "App de Android lista para el móvil (Cece → 📱 Móvil)"
} catch { Remove-Item "$destino\cece.apk.nuevo" -ErrorAction SilentlyContinue }

# 📱 El móvil por la Wi-Fi: el firewall de Windows deja entrar al puerto del móvil (8090) solo a cece-local-ai-run.exe,
# en redes privadas y públicas (un móvil haciendo de punto de acceso suele ser «pública»).  Sin vincular el móvil con
# su código, ese puerto no deja hacer nada.  Pide permiso de administrador una vez.
$reglaMovil = "Cece (móvil por la Wi-Fi)"
if (-not $env:CI -and -not (Get-NetFirewallRule -DisplayName $reglaMovil -ErrorAction SilentlyContinue | Where-Object { $_.Enabled -eq "True" })) {
    Paso "Dejo que el móvil llegue a Cece por la Wi-Fi: regla del firewall para el puerto 8090 (acepta el aviso de administrador)…"
    $orden = "Remove-NetFirewallRule -DisplayName '$reglaMovil' -ErrorAction SilentlyContinue; " +
             "New-NetFirewallRule -DisplayName '$reglaMovil' -Direction Inbound -Action Allow -Protocol TCP -LocalPort 8090 " +
             "-Program '$destino\cece-local-ai-run.exe' -Profile Private,Public | Out-Null"
    try {
        $p = Start-Process powershell -Verb RunAs -WindowStyle Hidden -Wait -PassThru -ArgumentList @("-NoProfile", "-Command", $orden)
        if ($p.ExitCode -eq 0) { Bien "Firewall: el móvil puede conectarse" }
        else { Write-Host "  (no se puso la regla del firewall: en Cece → 📱 Móvil hay un botón para ponerla)" -ForegroundColor DarkGray }
    } catch { Write-Host "  (sin permiso de administrador no hay regla del firewall: en Cece → 📱 Móvil hay un botón para ponerla)" -ForegroundColor DarkGray }
}

# Plugins para las IAs, carpeta de modelos y carpeta del usuario (el programa mueve ahí lo de versiones anteriores)
$datos = Join-Path $env:LOCALAPPDATA "cece-local-ai"
New-Item -ItemType Directory -Force -Path (Join-Path $datos "Modelos") | Out-Null          # todos los modelos
New-Item -ItemType Directory -Force -Path (Join-Path $datos "UserAndChats") | Out-Null     # chats, recuerdos y datos del usuario
# Los plugins de serie van dentro del programa: se instalan solos al abrirlo (sin pisar los que hayas cambiado).
Write-Host "✓ Instalado en $destino  ·  plugins: $datos\plugins  ·  modelos: $datos\Modelos  ·  usuario y chats: $datos\UserAndChats" -ForegroundColor Green

$path = [Environment]::GetEnvironmentVariable("Path", "User")
if (-not (($path -split ";") | Where-Object { $_ -eq $destino })) {
    if (Pregunta "¿Añadir $destino a tu PATH para usarlo desde cualquier terminal?") {
        $nuevo = if ($path) { "$path;$destino" } else { $destino }
        [Environment]::SetEnvironmentVariable("Path", $nuevo, "User")
        Write-Host "  Listo. Abre una terminal nueva."
    }
}
try { Ejecutar "$destino\cece-local-ai-run.exe" equipo }
catch {
    if ("$($_.Exception.Message)" -match "4551|Application Control|control de aplicaciones") { ExplicarSmartAppControl }
    else { Write-Host "⚠ No pude abrir cece-local-ai-run.exe: $($_.Exception.Message)" -ForegroundColor Yellow }
}
# 🔌 Claude Code, Codex, OpenCode, Continue, Aider: si están instalados, cece se añade como una opción más (su cuenta de
# siempre sigue siendo la de por defecto).  Lo hace cada instalación y cada actualización.
if (-not $env:CECE_SIN_INTEGRAR) {
    try { Ejecutar "$destino\cece-local-ai-run.exe" integrate --auto } catch { Write-Host "  (no pude conectar las herramientas de programación: $($_.Exception.Message))" -ForegroundColor DarkGray }
}
if (($appAbierta -or $env:CECE_REABRIR_APP) -and (Test-Path "$destino\cece-app.exe")) {
    Start-Process "$destino\cece-app.exe"
    Bien "La app se ha vuelto a abrir, ya actualizada (motor, app y panel)"
}
Write-Host "`n  Siguiente:  abre «Cece» desde el menú Inicio (o: cece app)  ·  en la terminal: cece-local-ai-run instalar qwen3.6-35b-a3b   y luego   cece-local-ai-run chat"
Write-Host "  Ajustes:    cece-local-ai-run config        ·  Autocompletar con Tab:  cece-local-ai-run completar powershell | Out-String | Invoke-Expression"
Write-Host "  Poner todo al día más adelante:  cece-local-ai-run actualizar programa   (o vuelve a lanzar este instalador)"
