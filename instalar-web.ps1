# Instalador de cece-local-ai-run para Windows, en una línea (PowerShell):
#
#   irm https://raw.githubusercontent.com/cece131015-ctrl/cece-local-ai-run/main/instalar-web.ps1 | iex
#
# Descarga el código, comprueba lo que falta (Git, CMake, Visual Studio Build Tools; ofrece instalarlo con winget),
# lo compila con instalar.ps1 y deja cece-local-ai-run.exe listo.  No toca nada fuera de %LOCALAPPDATA% salvo lo que
# aceptes (instalar herramientas con winget, añadir al PATH).
# Opciones por variable de entorno ANTES de lanzarlo:   $env:CECE_BACKENDS = "vulkan"   (auto | cuda,vulkan | ...)
#                                                       $env:CECE_RAMA = "main"          $env:CECE_NATIVO = "1"
& {
    $ErrorActionPreference = "Stop"
    $repo = "https://github.com/cece131015-ctrl/cece-local-ai-run.git"
    $rama = if ($env:CECE_RAMA) { $env:CECE_RAMA } else { "main" }
    $raiz = Join-Path $env:LOCALAPPDATA "cece-local-ai"
    $src  = Join-Path $raiz "src"

    function Si($q) { $r = Read-Host "$q [S/n]"; return ($r -eq "" -or $r -match "^[sSyY]") }
    function Winget($id, $nombre, $extra) {
        if (-not (Get-Command winget -ErrorAction SilentlyContinue)) {
            Write-Host "✗ Falta $nombre y no hay winget para instalarlo. Instálalo a mano y vuelve a lanzar esto." -ForegroundColor Red; return $false
        }
        if (-not (Si "Falta $nombre. ¿Instalarlo con winget?")) { return $false }
        $a = @("install", "--id", $id, "-e", "--accept-package-agreements", "--accept-source-agreements")
        if ($extra) { $a += @("--override", $extra) }
        & winget @a
        return $true
    }
    function RecargarPath {
        $env:Path = [Environment]::GetEnvironmentVariable("Path", "Machine") + ";" + [Environment]::GetEnvironmentVariable("Path", "User")
    }

    Write-Host "`n🧠 cece-local-ai-run · instalador" -ForegroundColor Cyan

    # 1) Herramientas
    $instalo = $false
    if (-not (Get-Command git -ErrorAction SilentlyContinue)) { if (Winget "Git.Git" "Git" $null) { $instalo = $true } }
    if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) { if (Winget "Kitware.CMake" "CMake" $null) { $instalo = $true } }
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $hayVs = (Test-Path $vswhere) -and (& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath)
    if (-not $hayVs) {
        if (Winget "Microsoft.VisualStudio.2022.BuildTools" "Visual Studio 2022 Build Tools (C++, ~6 GB)" "--add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --passive") { $instalo = $true }
    }
    if ($instalo) { RecargarPath }
    foreach ($c in "git", "cmake") {
        if (-not (Get-Command $c -ErrorAction SilentlyContinue)) {
            Write-Host "✗ $c no aparece todavía. Cierra y abre PowerShell y vuelve a lanzar el instalador." -ForegroundColor Yellow; return
        }
    }

    # 2) Código
    New-Item -ItemType Directory -Force -Path $raiz | Out-Null
    if (Test-Path (Join-Path $src ".git")) {
        Write-Host "⬇  Actualizando el código…"
        git -C $src fetch --depth 1 origin $rama; git -C $src checkout -f FETCH_HEAD
    } else {
        Write-Host "⬇  Descargando el código…"
        git clone --depth 1 --branch $rama $repo $src
    }
    if ($LASTEXITCODE -ne 0) { Write-Host "✗ No pude descargar el código de $repo" -ForegroundColor Red; return }

    # 3) Compilar e instalar (tarda: compila el motor y llama.cpp)
    Write-Host "🔨 Compilando (puede tardar bastantes minutos)…"
    Set-Location $src
    $a = @{}
    if ($env:CECE_BACKENDS) { $a.Backends = $env:CECE_BACKENDS }
    if ($env:CECE_NATIVO) { $a.Nativo = $true }
    & (Join-Path $src "instalar.ps1") @a
}
