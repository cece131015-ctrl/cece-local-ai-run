# Compila e instala cece-local-ai-run en Windows, para cualquier gráfica.
#
#   .\instalar.ps1                    detecta lo que hay: CUDA (NVIDIA) y/o Vulkan (NVIDIA, AMD, Intel)
#   .\instalar.ps1 -Backends cuda,vulkan    (elige: cuda o vulkan con NVIDIA; nvdriver es solo para Linux)
#   .\instalar.ps1 -Backends vulkan,hip      + ROCm para Radeon (necesita el AMD HIP SDK y Ninja)  [experimental]
#   .\instalar.ps1 -Backends vulkan,sycl     + SYCL para Intel Arc (necesita Intel oneAPI y Ninja)  [experimental]
#   .\instalar.ps1 -Nativo                   solo para este PC (compila más rápido, no sirve en otros equipos)
#   .\instalar.ps1 -Hecho CARPETA            instala lo ya compilado que hay en esa carpeta (lo usa instalar-web.ps1)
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
param([string]$Backends = "auto", [switch]$Nativo, [switch]$SinCuda, [string]$Hecho = "")
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot
try { [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12 } catch {}
$ProgressPreference = "SilentlyContinue"   # sin barras de progreso: descargar y descomprimir va mucho más rápido

# 💪 Windows en ARM (Snapdragon y otros arm64): se compila para ARM64 con las herramientas ARM64 de Visual Studio.
$esArm = ($env:PROCESSOR_ARCHITECTURE -eq "ARM64") -or ($env:PROCESSOR_ARCHITEW6432 -eq "ARM64")
$plataforma = if ($esArm) { "ARM64" } else { "x64" }
$componenteVc = if ($esArm) { "Microsoft.VisualStudio.Component.VC.Tools.ARM64" } else { "Microsoft.VisualStudio.Component.VC.Tools.x86.x64" }

function Falta($que, $como) { Write-Host "✗ Missing $que. $como" -ForegroundColor Red; exit 1 }
function Pregunta($q) {
    # Sin teclado (tareas automáticas, CI) o con CECE_SI=1 se responde que sí en vez de quedarse esperando.
    if ($env:CECE_SI -or [Console]::IsInputRedirected) { Write-Host "$q [Y/n] y"; return $true }
    $r = Read-Host "$q [Y/n]"; return ($r -eq "" -or $r -match "^[sSyY]")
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
function RecargarVariables {
    # CUDA y Vulkan dejan su carpeta en variables del sistema.  Una ventana abierta antes de instalarlos (o por otro
    # programa) no las tiene, y sin CUDA_PATH_V13_5 Visual Studio no encuentra cudart_static.lib (LNK1181).
    foreach ($ambito in "Machine", "User") {
        $v = [Environment]::GetEnvironmentVariables($ambito)
        foreach ($k in @($v.Keys | Where-Object { $_ -match "^(CUDA_PATH.*|VULKAN_SDK|VK_SDK_PATH)$" })) {
            if (-not (Test-Path "env:$k")) { Set-Item "env:$k" $v[$k] }
        }
    }
}
RecargarVariables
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
        Write-Host "🔄 Looking for a new version of $nombre…" -ForegroundColor DarkGray
        & winget upgrade --id $id -e --silent --accept-package-agreements --accept-source-agreements *> $null
        $c = $LASTEXITCODE
    } finally { $ErrorActionPreference = $antes }
    if ($c -eq 0) { Bien "$nombre updated." }
    elseif ($c -eq -1978335189) { Bien "$nombre is up to date." }   # APPINSTALLER_CLI_ERROR_UPDATE_NOT_APPLICABLE
    else { Write-Host "  (couldn't update $nombre now, code ${c}: keeping the current one)" -ForegroundColor DarkGray }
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
        if (& git status --porcelain --untracked-files=no) { Write-Host "  (you have changes in the code: not updating it)" -ForegroundColor DarkGray; return }
        $hash = [IO.File]::ReadAllText($PSCommandPath)
        Write-Host "🔄 Getting the latest cece-local-ai-run…" -ForegroundColor DarkGray
        & git pull --ff-only *> $null
        if ($LASTEXITCODE -ne 0) { Write-Host "  (couldn't update the code: keeping the current one)" -ForegroundColor DarkGray; return }
    } finally { $ErrorActionPreference = $antes }
    $env:CECE_CODIGO_AL_DIA = "1"
    if ([IO.File]::ReadAllText($PSCommandPath) -ne $hash) {
        Bien "Code updated: going on with the new installer."
        & $PSCommandPath @script:argumentos
        exit $LASTEXITCODE
    }
    Bien "Code up to date."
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
    Write-Host "✗ Windows Smart App Control is ON." -ForegroundColor Red
    Write-Host "  It blocks any program built on this PC (error 4551 / MSB8066), so cece-local-ai-run can't be"
    Write-Host "  built or opened while it's on. No installer can fix this: it's a Windows protection."
    Write-Host "  If you decide to turn it off: Start menu → search «Smart App Control» → Off, and run"
    Write-Host "  the installer again. On recent Windows 11 (24H2 build 26100.8116 or later) it can be turned on again afterwards;"
    Write-Host "  on older ones, turning it back on needs a Windows reset."
    Write-Host ""
}
$sac = EstadoSmartAppControl
if ($sac -eq 1) { ExplicarSmartAppControl; exit 1 }
if ($sac -eq 2) { Write-Host "Smart App Control is in evaluation mode (it doesn't block). If Windows turns it on later, it will block the program." -ForegroundColor Yellow }
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"

# ================================================================ Compilar (con -Hecho no hace falta)
$lista = @()
$bin = $Hecho
if (-not $Hecho) {
# ---------------------------------------------------------------- Git
function ConseguirGit {
    if (Existe git) { Bien "Git already installed."; ActualizarWinget "Git.Git" "Git"; return }
    foreach ($g in @("$env:ProgramFiles\Git\cmd", "${env:ProgramFiles(x86)}\Git\cmd", "$env:LOCALAPPDATA\Programs\Git\cmd")) {
        if (Test-Path (Join-Path $g "git.exe")) { $env:Path = "$g;$env:Path"; Bien "Git found in $g."; return }
    }
    if (Existe winget) {
        Paso "Git is missing: installing it with winget (accept the administrator prompt if it shows)…"
        Ejecutar winget install --id Git.Git -e --silent --accept-package-agreements --accept-source-agreements
        RecargarPath
        $g = Join-Path $env:ProgramFiles "Git\cmd"
        if (Test-Path (Join-Path $g "git.exe")) { $env:Path = "$g;$env:Path" }
        if (Existe git) { Bien "Git installed."; return }
    }
    # Sin winget (o si falló): Git portátil, sin administrador
    $dir = Join-Path $herramientas "mingit"
    if (-not (Test-Path (Join-Path $dir "cmd\git.exe"))) {
        Paso "Downloading portable Git (~50 MB)…"
        New-Item -ItemType Directory -Force -Path $dir | Out-Null
        $zip = Join-Path $herramientas "mingit.zip"
        try {
            Invoke-WebRequest -UseBasicParsing -Uri "https://github.com/git-for-windows/git/releases/download/v2.47.1.windows.1/MinGit-2.47.1-64-bit.zip" -OutFile $zip
            Expand-Archive -Force -Path $zip -DestinationPath $dir
        } catch { Falta "Git" "Couldn't download it ($($_.Exception.Message)). Install it by hand: https://git-scm.com/download/win" }
        Remove-Item $zip -ErrorAction SilentlyContinue
    }
    $env:Path = "$dir\cmd;$env:Path"
    if (-not (Existe git)) { Falta "Git" "The download didn't leave git.exe in $dir\cmd. Install it by hand: https://git-scm.com/download/win" }
    Bien "Portable Git ready."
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
        Bien "Visual Studio with C++ already installed."
        ActualizarWinget "Microsoft.VisualStudio.2022.BuildTools" "Visual Studio 2022 Build Tools (si hay versión nueva, tarda)"
        return
    }
    Paso "Visual Studio 2022 Build Tools with C++ is missing (~6 GB, it takes a while). Accept the administrator prompt…"
    $opciones = "--add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --passive --norestart --wait"
    if ($esArm) { $opciones = "--add Microsoft.VisualStudio.Workload.VCTools --add Microsoft.VisualStudio.Component.VC.Tools.ARM64 --includeRecommended --passive --norestart --wait" }
    # El instalador oficial sirve tanto si no hay nada como si Visual Studio ya está pero sin C++ (winget, en ese caso,
    # dice "ya instalado" y no añade el componente).
    try {
        New-Item -ItemType Directory -Force -Path $herramientas | Out-Null
        $exe = Join-Path $herramientas "vs_BuildTools.exe"
        Invoke-WebRequest -UseBasicParsing -Uri "https://aka.ms/vs/17/release/vs_BuildTools.exe" -OutFile $exe
        $p = Start-Process -FilePath $exe -ArgumentList $opciones -Verb RunAs -Wait -PassThru
        Write-Host "  (installer finished, code $($p.ExitCode))"
    } catch {
        Write-Host "  Couldn't use the direct installer ($($_.Exception.Message))." -ForegroundColor Yellow
        if (Existe winget) {
            Paso "Trying winget…"
            Ejecutar winget install --id Microsoft.VisualStudio.2022.BuildTools -e --accept-package-agreements --accept-source-agreements --override $opciones
        }
    }
    if (-not (RutaVs)) { Falta "Visual Studio 2022 Build Tools with C++" "The install didn't finish (if it asked to restart, restart and run the installer again). By hand: https://visualstudio.microsoft.com/visual-cpp-build-tools/ → 'Desarrollo para el escritorio con C++'." }
    Bien "Visual Studio Build Tools installed."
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
        Bien "CMake already installed: using it."
        $antes = Split-Path (Get-Command cmake).Source
        ActualizarWinget "Kitware.CMake" "CMake"
        RecargarPath
        if (CMakeValido) { return }
        if (Test-Path (Join-Path $antes "cmake.exe")) { $env:Path = "$antes;$env:Path"; if (CMakeValido) { return } }
        Write-Host "  (the CMake just updated doesn't know your Visual Studio here: looking for another)" -ForegroundColor DarkGray
    }
    $candidatos = @((Join-Path $env:ProgramFiles "CMake\bin"))
    $vs = RutaVs
    if ($vs) { $candidatos += (Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin") }
    foreach ($c in $candidatos) {
        if (Test-Path (Join-Path $c "cmake.exe")) {
            $env:Path = "$c;$env:Path"
            if (CMakeValido) { Bien "CMake found in $c."; return }
        }
    }
    # 2) No hay: se descarga lo necesario (CMake portátil, sin administrador ni winget) y se usa en esta instalación.
    $dir = $herramientas
    $sufijo = if ($esArm) { "windows-arm64" } else { "windows-x86_64" }
    $bin = Join-Path $dir "cmake-4.2.1-$sufijo\bin"   # 4.2 ya conoce Visual Studio 2026
    if (-not (Test-Path (Join-Path $bin "cmake.exe"))) {
        Paso "No CMake: downloading what's needed (~40 MB)…"
        New-Item -ItemType Directory -Force -Path $dir | Out-Null
        $zip = Join-Path $dir "cmake.zip"
        try {
            Invoke-WebRequest -UseBasicParsing -Uri "https://github.com/Kitware/CMake/releases/download/v4.2.1/cmake-4.2.1-$sufijo.zip" -OutFile $zip
            Expand-Archive -Force -Path $zip -DestinationPath $dir
        } catch { Falta "CMake" "Couldn't download it ($($_.Exception.Message)). Install it by hand: winget install Kitware.CMake" }
        Remove-Item $zip -ErrorAction SilentlyContinue
    }
    if (-not (Test-Path (Join-Path $bin "cmake.exe"))) { Falta "CMake" "The download didn't leave cmake.exe in $bin" }
    $env:Path = "$bin;$env:Path"
    if (-not (CMakeValido)) { Falta "a CMake that knows your Visual Studio" "Install a new one: winget install Kitware.CMake" }
    Bien "CMake ready in $bin"
}

# 🦀 Rust (opcional): Magnitude y LocalMaxxer (motores) van en Rust, y también los plugins de GitHub y los turnos de la
# gráfica y la RAM (sin cargo: los turnos, en C++, y los plugins de GitHub no van).
function ConseguirRust {
    RecargarPath
    $cargo = Join-Path $env:USERPROFILE ".cargo\bin"
    if ((Test-Path "$cargo\cargo.exe") -and -not (Existe cargo)) { $env:Path = "$cargo;$env:Path" }
    if (Existe cargo) {
        ActualizarWinget "Rustlang.Rustup" "Rust (rustup)"
        Bien "Rust: $((& cargo --version) 2>$null)"
        return
    }
    if (-not (Existe winget)) { Write-Host "  (without Rust there's no Cece Gigant Model Motor, no LocalMaxxer and no plugins from GitHub; for Rust install rustup from https://rustup.rs)" -ForegroundColor DarkGray; return }
    if (-not (Pregunta "Install Rust (rustup, from rust-lang.org) to build Cece Gigant Model Motor and LocalMaxxer (engines that use your GPU without the CUDA Toolkit) and the plugins from GitHub?")) { return }
    Paso "Installing Rust with winget…"
    Ejecutar winget install --id Rustlang.Rustup -e --silent --accept-package-agreements --accept-source-agreements
    RecargarPath
    if ((Test-Path "$cargo\cargo.exe") -and -not (Existe cargo)) { $env:Path = "$cargo;$env:Path" }
    if (Existe rustup) { Ejecutar rustup default stable-msvc }
    if (Existe cargo) { Bien "Rust installed" } else { Write-Host "⚠ Couldn't install Rust: going on without Cece Gigant Model Motor, LocalMaxxer and the plugins from GitHub." -ForegroundColor Yellow }
}

ConseguirGit
ActualizarCodigo
ConseguirVs
ConseguirCMake
ConseguirRust
if (-not (Existe curl.exe)) { Falta "curl" "It comes with Windows 10/11; update Windows." }

# Generador de CMake: el Visual Studio con C++ más nuevo que conozca este CMake
if ($script:binCMake) { $env:Path = "$($script:binCMake);$env:Path" }
$generador = GeneradorConocido
if (-not $generador) {
    $c = Get-Command cmake -ErrorAction SilentlyContinue
    Falta "a CMake that knows your Visual Studio" ("Update it: winget upgrade Kitware.CMake  (now: " + $(if ($c) { "$($c.Source), $((& cmake --version | Select-Object -First 1))" } else { "none on the PATH" }) + "; Visual Studio: " + ((GeneradoresVs) -join ", ") + ")")
}
Bien "Compiler: $generador"

# ¿Qué gráficas hay?
$gpus = @()
try { $gpus = @(Get-CimInstance Win32_VideoController | ForEach-Object { $_.Name }) } catch {}
$hayNvidia = $gpus | Where-Object { $_ -match "NVIDIA|GeForce|RTX|Quadro" }
$hayAmd = $gpus | Where-Object { $_ -match "AMD|Radeon" }
$hayIntel = $gpus | Where-Object { $_ -match "Intel.*Arc|Arc\(TM\)|Intel.*Graphics" }
Write-Host "GPUs: $($gpus -join ' · ')"
# Una NVIDIA que Windows ha parado (código 43 y parecidos) no la puede usar ningún programa: mejor saberlo antes.
$parada = @()
try { $parada = @(Get-CimInstance Win32_VideoController | Where-Object { $_.Name -match "NVIDIA" -and $_.ConfigManagerErrorCode -ne 0 }) } catch {}
if ($parada.Count -gt 0) {
    Write-Host "⚠ Windows has stopped your $($parada[0].Name) (code $($parada[0].ConfigManagerErrorCode)): no program can use it now." -ForegroundColor Yellow
    Write-Host "  Restart the PC; if it's still like this, reinstall the NVIDIA driver. The install goes on." -ForegroundColor Yellow
}

function VulkanSdk {
    if ($env:VULKAN_SDK) { return $env:VULKAN_SDK }
    return [Environment]::GetEnvironmentVariable("VULKAN_SDK", "Machine")
}
function ConseguirVulkan {   # $true si hay Vulkan SDK (lo instala con winget si falta)
    if (VulkanSdk) { return $true }
    if (-not (Existe winget)) { return $false }
    Paso "Vulkan runs your GPU ($($gpus -join ', ')): installing the Vulkan SDK with winget (accept the administrator prompt)…"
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
# ⚡ Las generaciones de NVIDIA de este PC, para compilar CUDA solo para ellas («120a-real» en una RTX 50).  Sin decirlo,
# llama.cpp lo compila para ocho y tarda horas.  Vacío: no se sabe (o este CUDA no la conoce) y va para todas, como antes.
function ArquitecturasCuda($nombres, $soportadas) {
    $r = @()
    foreach ($n in $nombres) {
        if ($n -notmatch "NVIDIA|GeForce|RTX|Quadro") { continue }
        $a = switch -Regex ($n) {
            "Blackwell|RTX\s*50\d\d"                                { "120a"; break }
            "\bAda\b|RTX\s*40\d\d"                                      { "89"; break }
            "RTX\s*30\d\d|RTX\s*A\d{3,4}|RTX\s*2050|MX570"         { "86"; break }
            "RTX\s*20\d\d|GTX\s*16\d\d|Quadro RTX|MX4[5]0|\bT\d{3,4}\b" { "75"; break }
            default                                                 { "" }
        }
        if (-not $a -or $soportadas -notcontains "compute_$($a.TrimEnd('a'))") { return "" }
        if ($r -notcontains "$a-real") { $r += "$a-real" }
    }
    return ($r -join ";")
}
$cudaOk = [bool](CudaPath)
# ⚡ Con una NVIDIA, CUDA: llama.cpp y ik_llama.cpp usan la gráfica (ik_llama.cpp no tiene Vulkan).  Se instala con winget
# (unos 3 GB; acepta el aviso de administrador).  -SinCuda o CECE_SIN_CUDA=1 para no instalarlo.
if ($hayNvidia -and -not $esArm -and -not $cudaOk -and $Backends -eq "auto" -and -not $SinCuda -and -not $env:CECE_SIN_CUDA -and -not $env:CI -and (Existe winget)) {
    if (Pregunta "Your NVIDIA will be much faster with CUDA (ik_llama.cpp only uses it with CUDA). Install the CUDA Toolkit with winget (about 3 GB)?") {
        Paso "Installing the CUDA Toolkit with winget (it takes a while; accept the administrator prompt)…"
        Ejecutar winget install --id Nvidia.CUDA -e --silent --accept-package-agreements --accept-source-agreements
        RecargarVariables
        $cudaOk = [bool](CudaPath)
        if ($cudaOk) { Bien "CUDA Toolkit ready ($env:CUDA_PATH)" }
        else { Write-Host "⚠ Couldn't install the CUDA Toolkit: going on with Vulkan." -ForegroundColor Yellow }
    }
}

$lista = @()
if ($esArm) { Write-Host "💪 Windows on ARM (arm64): building for ARM64 (CPU; Vulkan if you already have the Vulkan SDK)." -ForegroundColor Cyan }
if ($Backends -eq "auto" -and $esArm) {
    if (VulkanSdk) { $lista += "vulkan" }   # (CUDA no existe en ARM; el Vulkan SDK de ARM64 no se instala solo)
} elseif ($Backends -eq "auto") {
    if ($cudaOk) { $lista += "cuda" }
    elseif ($hayNvidia) {
        Write-Host "Tip: with the CUDA Toolkit (12.8+ for the RTX 50) it will be faster:  winget install Nvidia.CUDA" -ForegroundColor Yellow
    }
    if (-not (VulkanSdk) -and ($hayAmd -or $hayIntel -or ($hayNvidia -and -not $cudaOk))) {
        if (-not (ConseguirVulkan)) { Write-Host "⚠ Couldn't install the Vulkan SDK: going on without it (CPU only)." -ForegroundColor Yellow }
    }
    if (VulkanSdk) { $lista += "vulkan" }
} else {
    $lista = @($Backends.ToLower().Split(",") | ForEach-Object { $_.Trim() } | Where-Object { $_ })
    if ($lista -contains "nvdriver") {   # (nvdriver es un driver del núcleo de Linux: aquí, CUDA)
        Write-Host "⚠ nvdriver only exists on Linux: on Windows I use CUDA." -ForegroundColor Yellow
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
$trabajos = [Environment]::ProcessorCount   # (con CUDA, según la RAM)
# On ARM64, MSVC can only build the CPU part for this machine (GGML_NATIVE): always native there.
if ($Nativo -or $esArm) { $flags += "-DCECE_UNIVERSAL=OFF"; $flags += "-DGGML_NATIVE=ON" } else { $flags += "-DCECE_UNIVERSAL=ON" }
if ($lista -contains "cuda") {
    if (-not $cudaOk) { Falta "the CUDA Toolkit" "winget install Nvidia.CUDA (12.8 or newer for the RTX 50)" }
    $flags += "-DGGML_CUDA=ON"
    # CECE_CUDA_TODAS=1: para todas las generaciones (una copia que sirva en otros PC; tarda horas).
    $arqs = ""
    if (-not $env:CECE_CUDA_TODAS) {
        $sop = @()
        try { $sop = @(& "$env:CUDA_PATH\bin\nvcc.exe" --list-gpu-arch | ForEach-Object { "$_".Trim() }) } catch {}
        $arqs = ArquitecturasCuda $gpus $sop
    }
    if ($arqs) { Bien "CUDA only for this PC's NVIDIA ($arqs): much faster to build" }
    else { Write-Host "  CUDA for every NVIDIA generation: building it can take hours." -ForegroundColor DarkGray }
    if ($arqs) { $flags += "-DCMAKE_CUDA_ARCHITECTURES=$arqs" } else { $flags += "-UCMAKE_CUDA_ARCHITECTURES" }
    # Cada archivo de CUDA puede pedir más de 1 GB: con pocos GB por núcleo, menos a la vez (si no, el PC se queda sin RAM).
    try {
        $gbRam = (Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB
        $script:trabajos = [Math]::Max(2, [Math]::Min([Environment]::ProcessorCount, [int][Math]::Floor($gbRam / 2)))
    } catch {}
}
if ($lista -contains "vulkan") {
    if (-not (ConseguirVulkan)) { Falta "the Vulkan SDK" "winget install KhronosGroup.VulkanSDK" }
    $env:VULKAN_SDK = VulkanSdk
    $flags += "-DGGML_VULKAN=ON"
}
if ($env:CECE_LLAMA_TAG) { $flags += "-DCECE_LLAMA_TAG=$env:CECE_LLAMA_TAG" }
if (-not ($lista | Where-Object { $_ -in @("cuda", "vulkan", "hip", "sycl") })) {
    Write-Host "⚠ No GPU backend: the engine will only use the CPU." -ForegroundColor Yellow
}

# Si la carpeta build se creó con otro generador (otra versión de Visual Studio), CMake se negaría: se rehace.
$cache = "build\CMakeCache.txt"
if (Test-Path $cache) {
    $g = Select-String -Path $cache -Pattern '^CMAKE_GENERATOR:INTERNAL=(.*)$' | ForEach-Object { $_.Matches[0].Groups[1].Value } | Select-Object -First 1
    if ($g -and $g -ne $generador) {
        Write-Host "⚠ The build folder uses another generator ($g): redoing it." -ForegroundColor Yellow
        Remove-Item -Recurse -Force build
    }
}

Write-Host "Building cece-local-ai-run ($([string]::Join(', ', (@($lista | Where-Object { $_ -ne 'cpu' }) + 'cpu')))). The first time it downloads the sources and takes a while…" -ForegroundColor Cyan
Ejecutar cmake -S . -B build -G $generador -A $plataforma @flags
if ($LASTEXITCODE -ne 0) { Falta "a CMake configure that works" "See the error above. If it talks about paths that are too long, install in a shorter folder (e.g. C:\cece)." }

# La compilación se guarda en un registro, para poder ver el error de verdad (el resumen de MSBuild, "MSB8066 ... código N",
# solo dice que algo falló).  Si falla, se reintenta una vez (a veces un antivirus bloquea un programa recién creado) y, si
# lo que falla es Vulkan, se termina la instalación sin él para que el programa funcione con la CPU.
$registro = Join-Path $env:LOCALAPPDATA "cece-local-ai\compilacion.log"
New-Item -ItemType Directory -Force -Path (Split-Path $registro) | Out-Null
Remove-Item $registro -ErrorAction SilentlyContinue
function Compilar {
    $antes = $ErrorActionPreference
    $ErrorActionPreference = "Continue"   # cmake escribe avisos por stderr y no deben cortar el script
    cmake --build build --config Release -j $trabajos 2>&1 | ForEach-Object { $l = "$_"; if ($l -eq 'System.Management.Automation.RemoteException') { '' } else { $l } } | Tee-Object -FilePath $registro -Append | Out-Host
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
        Write-Host "First errors in the log:" -ForegroundColor Yellow
        foreach ($l in $lineas) { Write-Host ("  " + $(if ($l.Length -gt 220) { $l.Substring(0, 220) + "…" } else { $l })) }
    }
    Write-Host "Full log: $registro" -ForegroundColor Yellow
}
$codigo = Compilar
if ($codigo -ne 0) {
    Write-Host "⚠ The build failed. Retrying once (it goes on where it was)…" -ForegroundColor Yellow
    $codigo = Compilar
}
if ($codigo -ne 0 -and (BloqueoDeWindows)) {
    # Sin Vulkan tampoco serviría: Windows bloquearía igual el programa al abrirlo.
    if ((EstadoSmartAppControl) -eq 1) { ExplicarSmartAppControl }
    else { Write-Host "✗ A Windows app control policy (Smart App Control or your company's) blocked a program that was just built (error 4551)." -ForegroundColor Red }
    Write-Host "Full log: $registro" -ForegroundColor Yellow
    exit 1
}
if ($codigo -ne 0 -and $Backends -eq "auto" -and ($lista -contains "vulkan")) {
    MostrarErrores
    Write-Host "⚠ The Vulkan part couldn't be built. Finishing the install without Vulkan (CPU only)." -ForegroundColor Yellow
    Write-Host "  To use the GPU: if the log says a program closed or was blocked, add %LOCALAPPDATA%\cece-local-ai to your antivirus exclusions," -ForegroundColor Yellow
    Write-Host "  or with an NVIDIA install the CUDA Toolkit (winget install Nvidia.CUDA) and run the installer again." -ForegroundColor Yellow
    $lista = @($lista | Where-Object { $_ -ne "vulkan" })
    $flags = @($flags | Where-Object { $_ -ne "-DGGML_VULKAN=ON" }) + "-DGGML_VULKAN=OFF"
    Ejecutar cmake -S . -B build -G $generador -A $plataforma @flags
    if ($LASTEXITCODE -ne 0) { Falta "a CMake configure without Vulkan" "See the error above." }
    $codigo = Compilar
}
if ($codigo -ne 0) {
    MostrarErrores
    Falta "a build that finishes" "See the errors above (or the log) and, if the program closed or was blocked, try with the antivirus paused or with the folder %LOCALAPPDATA%\cece-local-ai excluded."
}
$bin = "build\bin\Release"
$ggml = "build\_deps\llama_cpp-src\ggml"
if (-not (Test-Path "$bin\cece-local-ai-run.exe")) { Falta "cece-local-ai-run.exe" "The build finished but it isn't in $bin." }

# 🔀 Lector ik_llama.cpp: lee el prompt más rápido en la CPU y el motor propio escribe.  Es una biblioteca aparte: si no
# se puede compilar, el programa lee con llama.cpp como antes.
Write-Host "Building the ik_llama.cpp reader (it reads the prompt; the first time it downloads ik_llama.cpp and takes a while)…" -ForegroundColor Cyan
$antes = $ErrorActionPreference
$ErrorActionPreference = "Continue"
cmake --build build --config Release --target cece-ik -j $trabajos 2>&1 | ForEach-Object { $l = "$_"; if ($l -eq 'System.Management.Automation.RemoteException') { '' } else { $l } } | Tee-Object -FilePath $registro -Append | Out-Host
$codigoIk = $LASTEXITCODE
$ErrorActionPreference = $antes
if ($codigoIk -eq 0 -and (Test-Path "$bin\cece_ik.dll")) { Bien "ik_llama.cpp reader ready (cece_ik.dll)" }
else { Write-Host "⚠ The ik_llama.cpp reader couldn't be built: the own engine reads the prompt (log: $registro)" -ForegroundColor Yellow }

# ⚡ ik_llama.cpp entero (su servidor): ejecuta los modelos que el motor propio aún no sabe, en vez de llama.cpp.
Write-Host "Building the full ik_llama.cpp (the engine for the models the own engine can't run yet; it takes a while)…" -ForegroundColor Cyan
$antes = $ErrorActionPreference
$ErrorActionPreference = "Continue"
cmake --build build --config Release --target cece-ik-servidor -j $trabajos 2>&1 | ForEach-Object { $l = "$_"; if ($l -eq 'System.Management.Automation.RemoteException') { '' } else { $l } } | Tee-Object -FilePath $registro -Append | Out-Host
$codigoIkS = $LASTEXITCODE
$ErrorActionPreference = $antes
if ($codigoIkS -eq 0 -and (Test-Path "$bin\cece-ik-servidor.exe")) { Bien "Full ik_llama.cpp ready (cece-ik-servidor.exe)" }
else { Write-Host "⚠ The full ik_llama.cpp couldn't be built: llama.cpp (the backup) runs those models (log: $registro)" -ForegroundColor Yellow }

# 🌋 Magnitude (github.com/magnitudedev/magnitude, Apache 2.0): su motor en Rust.  Reparte el modelo entre la gráfica,
# la RAM y el SSD, deja la tabla Engram de Qwen4 y DeepSeek V4.1 en el SSD y usa la NVIDIA sin el CUDA Toolkit.
RecargarPath
$cargoDir = Join-Path $env:USERPROFILE ".cargo\bin"
if ((Test-Path "$cargoDir\cargo.exe") -and -not (Existe cargo)) { $env:Path = "$cargoDir;$env:Path" }
if ($env:CECE_SIN_MAGNITUDE) {
    Write-Host "  (CECE_SIN_MAGNITUDE: no Cece Gigant Model Motor)" -ForegroundColor DarkGray
} elseif (Existe cargo) {
    Write-Host "Building Cece Gigant Model Motor (it splits the model across GPU, RAM and SSD; the first time takes a while)…" -ForegroundColor Cyan
    $antes = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    cmake --build build --config Release --target cece-gigant 2>&1 | ForEach-Object { $l = "$_"; if ($l -eq 'System.Management.Automation.RemoteException') { '' } else { $l } } | Tee-Object -FilePath $registro -Append | Out-Host
    $codigoMag = $LASTEXITCODE
    $ErrorActionPreference = $antes
    if ($codigoMag -eq 0 -and (Test-Path "$bin\cece-gigant.exe")) { Bien "Cece Gigant Model Motor ready (cece-gigant.exe)" }
    else { Write-Host "⚠ Cece Gigant Model Motor couldn't be built: ik_llama.cpp runs those models (log: $registro)" -ForegroundColor Yellow }
} else {
    Write-Host "  (without Rust there's no Cece Gigant Model Motor: ik_llama.cpp runs the models it would run)" -ForegroundColor DarkGray
}

# 🏁 LocalMaxxer (github.com/LocalMaxxer/LocalMaxxer, MIT): solo su motor, en Rust y Vulkan.  Para los modelos MoE que no caben
# enteros en una gráfica dedicada.  Solo en x64 (no hay glslang hecho para ARM).
if ($env:CECE_SIN_LOCALMAXXER) {
    Write-Host "  (CECE_SIN_LOCALMAXXER: no LocalMaxxer)" -ForegroundColor DarkGray
} elseif ((Existe cargo) -and $env:PROCESSOR_ARCHITECTURE -eq "AMD64") {
    Write-Host "Building LocalMaxxer (for MoE models that don't fit in the graphics card; a couple of minutes)…" -ForegroundColor Cyan
    $antes = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    cmake --build build --config Release --target cece-localmaxxer 2>&1 | ForEach-Object { $l = "$_"; if ($l -eq 'System.Management.Automation.RemoteException') { '' } else { $l } } | Tee-Object -FilePath $registro -Append | Out-Host
    $codigoLmx = $LASTEXITCODE
    $ErrorActionPreference = $antes
    if ($codigoLmx -eq 0 -and (Test-Path "$bin\cece-localmaxxer.exe")) { Bien "LocalMaxxer ready (cece-localmaxxer.exe)" }
    else { Write-Host "⚠ LocalMaxxer couldn't be built: the other engines run those models (log: $registro)" -ForegroundColor Yellow }
}

# Backends extra que necesitan otro compilador: se compila solo su biblioteca y se pone junto al programa.
function BackendAparte($nombre, $cmakeFlags, $preparar) {
    if ($Nativo) { Write-Host "⚠ -$nombre only in universal mode (without -Nativo)" -ForegroundColor Yellow; return }
    if (-not (Existe ninja)) { Falta "Ninja (for $nombre)" "winget install Ninja-build.Ninja" }
    $dir = "build-$nombre"
    # Un .bat temporal: cmd.exe y las comillas de PowerShell no se llevan bien.
    $bat = Join-Path $env:TEMP "cece-$nombre.bat"
    $lineas = @("@echo off", "$preparar", "cmake -S $ggml -B $dir -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON -DGGML_BACKEND_DL=ON -DGGML_NATIVE=OFF -DGGML_CPU=OFF $cmakeFlags || exit /b 1", "cmake --build $dir --target ggml-$nombre || exit /b 1")
    Set-Content -Path $bat -Value $lineas -Encoding ASCII
    Ejecutar cmd /c $bat
    if ($LASTEXITCODE -ne 0) { Write-Host "⚠ ggml-$nombre couldn't be built (going on with the rest)" -ForegroundColor Yellow; return }
    Copy-Item "$dir\bin\ggml-$nombre.dll" $bin -Force
    Bien "ggml-$nombre.dll added"
}
if ($lista -contains "hip") {
    if (-not $env:HIP_PATH) { Falta "the AMD HIP SDK" "https://www.amd.com/en/developer/resources/rocm-hub/hip-sdk.html" }
    $targets = "gfx1030;gfx1031;gfx1032;gfx1100;gfx1101;gfx1102;gfx1103;gfx1150;gfx1151;gfx1200;gfx1201"
    $vs = RutaVs
    BackendAparte "hip" "-DCMAKE_C_COMPILER=`"$env:HIP_PATH\bin\clang.exe`" -DCMAKE_CXX_COMPILER=`"$env:HIP_PATH\bin\clang++.exe`" -DGGML_HIP=ON -DGPU_TARGETS=`"$targets`"" "call `"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul || exit /b 1"
}
if ($lista -contains "sycl") {
    $oneapi = if ($env:ONEAPI_ROOT) { $env:ONEAPI_ROOT } else { "${env:ProgramFiles(x86)}\Intel\oneAPI" }
    if (-not (Test-Path "$oneapi\setvars.bat")) { Falta "Intel oneAPI Base Toolkit" "winget install Intel.OneAPI.BaseToolkit" }
    BackendAparte "sycl" "-DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=icx -DGGML_SYCL=ON" "call `"$oneapi\setvars.bat`" intel64 >nul || exit /b 1"
}

}
# ================================================================ Instalar
# El programa y todas sus bibliotecas en la misma carpeta.
$destino = Join-Path $env:LOCALAPPDATA "cece-local-ai\bin"
New-Item -ItemType Directory -Force -Path $destino | Out-Null
# Si el programa aún se está cerrando (actualizar programa), se espera un poco antes de reemplazarlo.
# La app (cece-app.exe) se cierra sola si se lo pide el instalador: al salir para su motor de forma ordenada.
# (si estaba abierta, se vuelve a abrir al acabar: la app, el código y el panel quedan al día de una vez)
$appAbierta = [bool](Get-Process cece-app -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$destino\*" })
Get-Process cece-app -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$destino\*" } | ForEach-Object { $_.CloseMainWindow() | Out-Null }
# Si se está cerrando (se actualiza a sí mismo), se le da un momento.  Si está abierto (una terminal, «cece serve»…), da igual.
foreach ($i in 1..15) {
    $abiertos = @(Get-Process cece-local-ai-run, cece, cece-app, cece-ik-servidor, cece-ik-servidor-cuda, cece-gigant, cece-localmaxxer, cece-magnitude -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$destino\*" })
    if ($abiertos.Count -eq 0) { break }
    Start-Sleep 1
}
# 📦 Todo o nada.  Windows no deja borrar ni escribir un programa abierto, pero sí cambiarle el nombre: los archivos nuevos se
# preparan al lado y, uno a uno, el viejo se aparta y el nuevo ocupa su sitio.  Un Cece abierto sigue con los suyos hasta que se
# cierre.  Si algo falla a mitad (el disco lleno, el antivirus…), se deja todo como estaba.
function Colocar($de, $a) {
    $viejos = "$a.viejo"
    Remove-Item -Recurse -Force "$a.nuevo", $viejos -ErrorAction SilentlyContinue   # (lo que seguía abierto la otra vez)
    New-Item -ItemType Directory -Force -Path "$a.nuevo", $viejos | Out-Null
    $nuevos = (Get-Item -LiteralPath "$a.nuevo").FullName
    $hechos = New-Object System.Collections.ArrayList
    try {
        Copy-Item "$de\*" $nuevos -Recurse -Force -ErrorAction Stop
        foreach ($f in @(Get-ChildItem -LiteralPath $nuevos -Recurse -File)) {
            $sitio = Join-Path $a $f.FullName.Substring($nuevos.Length + 1)
            New-Item -ItemType Directory -Force -Path (Split-Path $sitio) | Out-Null
            $apartado = $null
            if (Test-Path -LiteralPath $sitio) {
                $apartado = Join-Path $viejos ([guid]::NewGuid().ToString("N"))
                [IO.File]::Move($sitio, $apartado)
            }
            [void]$hechos.Add(@($sitio, $apartado))
            [IO.File]::Move($f.FullName, $sitio)
        }
    } catch {
        $fallo = $_
        for ($k = $hechos.Count - 1; $k -ge 0; $k--) {
            Remove-Item -LiteralPath $hechos[$k][0] -Force -ErrorAction SilentlyContinue
            if ($hechos[$k][1]) { try { [IO.File]::Move($hechos[$k][1], $hechos[$k][0]) } catch {} }
        }
        throw $fallo
    } finally { Remove-Item -Recurse -Force $nuevos, $viejos -ErrorAction SilentlyContinue }
}
try {
    Remove-Item -Force "$destino\cece-magnitude.exe" -ErrorAction SilentlyContinue   # (ahora es cece-gigant.exe)
    if ($Hecho) {
        # Si aquí se compiló ik_llama.cpp con CUDA y el paquete no trae el suyo, se conserva (aparte: el nuevo va con la CPU).
        if ((Test-Path "$destino\cece-ik-servidor.gpu") -and (Test-Path "$destino\cece-ik-servidor.exe")) {
            if (-not (Test-Path "$bin\cece-ik-servidor-cuda.exe")) {
                Move-Item -Force "$destino\cece-ik-servidor.exe" "$destino\cece-ik-servidor-cuda.exe"
                Copy-Item -Force "$destino\cece-ik-servidor.gpu" "$destino\cece-ik-servidor-cuda.gpu"
            }
            Remove-Item -Force "$destino\cece-ik-servidor.gpu"
        }
    } else {
        # Lo recién compilado es para esta CPU y esta gráfica: fuera las copias del instalador rápido, que irían antes.
        Remove-Item -Recurse -Force "$destino\avx512", "$destino\cece-ik-servidor-cuda.*", "$destino\piezas.txt" -ErrorAction SilentlyContinue
    }
    Colocar $bin $destino
    if ($abiertos.Count -gt 0) {
        Write-Host "ℹ You had Cece open (process $(($abiertos | ForEach-Object { $_.Id }) -join ', ')): it keeps running the version from before. Close it and open it again to use the new one." -ForegroundColor Yellow
    }
}
catch { Falta "access to $destino" "Nothing was changed: the version you had is still there. Close Cece if it's open and run the installer again. ($($_.Exception.Message))" }
# Alias corto: «cece» hace lo mismo que «cece-local-ai-run» (si ya hay otro programa llamado cece, no se pisa).
$otro = Get-Command cece -ErrorAction SilentlyContinue | Where-Object { $_.Source -and -not $_.Source.StartsWith($destino, [StringComparison]::OrdinalIgnoreCase) } | Select-Object -First 1
if ($otro) { Write-Host "  (there's already another «cece» in $($otro.Source): the short alias isn't made)" -ForegroundColor DarkGray }
else {
    try {
        $solo = Join-Path $env:TEMP "cece-alias"
        New-Item -ItemType Directory -Force -Path $solo | Out-Null
        Copy-Item "$destino\cece-local-ai-run.exe" "$solo\cece.exe" -Force
        Colocar $solo $destino
        Remove-Item -Recurse -Force $solo -ErrorAction SilentlyContinue
        Bien "Short alias: cece (same as cece-local-ai-run)"
    }
    catch { Write-Host "  (couldn't make the cece alias: $($_.Exception.Message))" -ForegroundColor DarkGray }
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
        if ((Test-Path $escritorio) -or (Pregunta "Put Cece (the app) on the desktop?")) { AccesoDirecto $escritorio }
        Bien "App: Cece in the Start menu (cece-app.exe: the panel in its own window, with the engine started for you)"
    } catch { Write-Host "  (couldn't make the app shortcuts: $($_.Exception.Message))" -ForegroundColor DarkGray }
} else {
    Write-Host "  (no cece-app.exe app: the build needs to download the WebView2 SDK; the terminal program works the same)" -ForegroundColor DarkGray
}
# 🎬 ffmpeg: para los vídeos que crea el agente, la cámara y ver en el móvil películas en cualquier formato (convertidas
# al vuelo con la gráfica).  Con winget, sin preguntar; si ya está, se pone al día.
if (-not $env:CI) {
    if (Existe ffmpeg) { ActualizarWinget "Gyan.FFmpeg" "ffmpeg" }
    elseif (Existe winget) {
        Paso "Installing ffmpeg with winget (agent videos and movies on the phone)…"
        Ejecutar winget install --id Gyan.FFmpeg -e --silent --accept-package-agreements --accept-source-agreements
        RecargarPath
        if (Existe ffmpeg) { Bien "ffmpeg ready" } else { Write-Host "  (ffmpeg shows up when you open a new terminal)" -ForegroundColor DarkGray }
    }
}

# 📲 Cece para Android: la app del móvil (la publica GitHub en la versión «android-latest»).  El móvil la descarga desde
# Cece → 📱 Móvil.  Si no se puede bajar ahora, el móvil sigue funcionando con el navegador.
try {
    Invoke-WebRequest -UseBasicParsing -Uri "https://github.com/cece131015-ctrl/cece-local-ai-run/releases/download/android-latest/cece.apk" -OutFile "$destino\cece.apk.nuevo"
    Move-Item -Force "$destino\cece.apk.nuevo" "$destino\cece.apk"
    Bien "Android app ready for the phone (Cece → 📱 Phone)"
} catch { Remove-Item "$destino\cece.apk.nuevo" -ErrorAction SilentlyContinue }

# 📱 El móvil por la Wi-Fi: el firewall de Windows deja entrar al puerto del móvil (8090) solo a cece-local-ai-run.exe,
# en redes privadas y públicas (un móvil haciendo de punto de acceso suele ser «pública»).  Sin vincular el móvil con
# su código, ese puerto no deja hacer nada.  Pide permiso de administrador una vez.
$reglaMovil = "Cece (móvil por la Wi-Fi)"
if (-not $env:CI -and -not (Get-NetFirewallRule -DisplayName $reglaMovil -ErrorAction SilentlyContinue | Where-Object { $_.Enabled -eq "True" })) {
    Paso "Letting the phone reach Cece over Wi-Fi: firewall rule for port 8090 (accept the administrator prompt)…"
    $orden = "Remove-NetFirewallRule -DisplayName '$reglaMovil' -ErrorAction SilentlyContinue; " +
             "New-NetFirewallRule -DisplayName '$reglaMovil' -Direction Inbound -Action Allow -Protocol TCP -LocalPort 8090 " +
             "-Program '$destino\cece-local-ai-run.exe' -Profile Private,Public | Out-Null"
    try {
        $p = Start-Process powershell -Verb RunAs -WindowStyle Hidden -Wait -PassThru -ArgumentList @("-NoProfile", "-Command", $orden)
        if ($p.ExitCode -eq 0) { Bien "Firewall: the phone can connect" }
        else { Write-Host "  (the firewall rule wasn't added: Cece → 📱 Phone has a button for it)" -ForegroundColor DarkGray }
    } catch { Write-Host "  (no administrator permission, no firewall rule: Cece → 📱 Phone has a button for it)" -ForegroundColor DarkGray }
}

# Plugins para las IAs, carpeta de modelos y carpeta del usuario (el programa mueve ahí lo de versiones anteriores)
$datos = Join-Path $env:LOCALAPPDATA "cece-local-ai"
New-Item -ItemType Directory -Force -Path (Join-Path $datos "Modelos") | Out-Null          # todos los modelos
New-Item -ItemType Directory -Force -Path (Join-Path $datos "UserAndChats") | Out-Null     # chats, recuerdos y datos del usuario
# Los plugins de serie van dentro del programa: se instalan solos al abrirlo (sin pisar los que hayas cambiado).
Write-Host "✓ Installed in $destino  ·  plugins: $datos\plugins  ·  models: $datos\Modelos  ·  user and chats: $datos\UserAndChats" -ForegroundColor Green

$path = [Environment]::GetEnvironmentVariable("Path", "User")
if (-not (($path -split ";") | Where-Object { $_ -eq $destino })) {
    if (Pregunta "Add $destino to your PATH to use it from any terminal?") {
        $nuevo = if ($path) { "$path;$destino" } else { $destino }
        [Environment]::SetEnvironmentVariable("Path", $nuevo, "User")
        Write-Host "  Done. Open a new terminal."
    }
}
try { Ejecutar "$destino\cece-local-ai-run.exe" equipo }
catch {
    if ("$($_.Exception.Message)" -match "4551|Application Control|control de aplicaciones") { ExplicarSmartAppControl }
    else { Write-Host "⚠ Couldn't open cece-local-ai-run.exe: $($_.Exception.Message)" -ForegroundColor Yellow }
}
# 🔌 Claude Code, Codex, OpenCode, Continue, Aider: si están instalados, cece se añade como una opción más (su cuenta de
# siempre sigue siendo la de por defecto).  Lo hace cada instalación y cada actualización.
if (-not $env:CECE_SIN_INTEGRAR) {
    try { Ejecutar "$destino\cece-local-ai-run.exe" integrate --auto } catch { Write-Host "  (couldn't connect the coding tools: $($_.Exception.Message))" -ForegroundColor DarkGray }
}
if (($appAbierta -or $env:CECE_REABRIR_APP) -and (Test-Path "$destino\cece-app.exe")) {
    Start-Process "$destino\cece-app.exe"
    Bien "The app opened again, now updated (engine, app and panel)"
}
Write-Host "`n  Next:  open «Cece» from the Start menu (or: cece app)  ·  in the terminal: cece-local-ai-run install qwen3.6-35b-a3b   and then   cece-local-ai-run chat"
Write-Host "  Settings:    cece-local-ai-run config        ·  Tab completion:  cece-local-ai-run completion powershell | Out-String | Invoke-Expression"
Write-Host "  Update everything later:  cece-local-ai-run update program   (or run this installer again)"
if ($Hecho) { Set-Content (Join-Path $PSScriptRoot "instalado") "ok" }   # (instalar-web.ps1 lo mira: llegó hasta el final)
# 🎯 Para qué lo vas a usar (tres cosas como mucho): solo la primera vez y con alguien delante (ya compilado, lo pregunta instalar-web.ps1).
if (-not ($Hecho -or $env:CECE_SIN_PREGUNTAR -or $env:CECE_REABRIR_APP -or $env:CI)) {
    try { Start-Process -FilePath "$destino\cece-local-ai-run.exe" -ArgumentList "quiz", "--primera" -NoNewWindow -Wait } catch {}
}
