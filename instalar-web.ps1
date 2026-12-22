# Instalador de cece-local-ai-run para Windows, en una línea (PowerShell):
#
#   irm https://raw.githubusercontent.com/cece131015-ctrl/cece-local-ai-run/main/instalar-web.ps1 | iex
#
# Descarga el código y lo compila con instalar.ps1, que instala solo lo que falte (Git, Visual Studio Build Tools con
# C++, CMake y el Vulkan SDK) sin preguntar.  Volver a lanzarlo lo pone todo al día: el código de cece-local-ai-run y
# esas herramientas (con winget).  También: cece-local-ai-run actualizar programa  No toca nada fuera de %LOCALAPPDATA% salvo esas herramientas (con winget o
# el instalador oficial; piden permiso de administrador) y, si lo aceptas, añadir el programa al PATH.
# Opciones por variable de entorno ANTES de lanzarlo:   $env:CECE_BACKENDS = "vulkan"   (auto | cuda,vulkan | ...)
#                                                       $env:CECE_RAMA = "main"          $env:CECE_NATIVO = "1"
& {
    $ErrorActionPreference = "Stop"
    # Windows suele impedir ejecutar scripts (.ps1): solo en esta ventana se permite, para poder lanzar instalar.ps1.
    try { Set-ExecutionPolicy -Scope Process -ExecutionPolicy Bypass -Force } catch {}
    try { [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12 } catch {}
    $ProgressPreference = "SilentlyContinue"
    $repo = "https://github.com/cece131015-ctrl/cece-local-ai-run.git"
    $rama = if ($env:CECE_RAMA) { $env:CECE_RAMA } else { "main" }
    $raiz = Join-Path $env:LOCALAPPDATA "cece-local-ai"
    $src  = Join-Path $raiz "src"
    $herramientas = Join-Path $raiz "herramientas"

    function Existe($nombre) { return [bool](Get-Command $nombre -ErrorAction SilentlyContinue) }
    function Ejecutar {
        # git escribe su progreso por stderr: así no se convierte en un error que corte el script (ISE, VS Code, tareas).
        $prog = $args[0]
        $resto = @($args | Select-Object -Skip 1)
        $antes = $ErrorActionPreference
        $ErrorActionPreference = "Continue"
        try { & $prog @resto 2>&1 | ForEach-Object { $l = "$_"; if ($l -eq 'System.Management.Automation.RemoteException') { '' } else { $l } } | Out-Host } finally { $ErrorActionPreference = $antes }
    }
    function RecargarPath {
        $env:Path = [Environment]::GetEnvironmentVariable("Path", "Machine") + ";" + [Environment]::GetEnvironmentVariable("Path", "User") + ";" + $env:Path
    }
    function ConseguirGit {
        if (Existe git) { return }
        foreach ($g in @("$env:ProgramFiles\Git\cmd", "${env:ProgramFiles(x86)}\Git\cmd", "$env:LOCALAPPDATA\Programs\Git\cmd")) {
            if (Test-Path (Join-Path $g "git.exe")) { $env:Path = "$g;$env:Path"; return }
        }
        if (Existe winget) {
            Write-Host "⬇  Git is missing: installing it with winget (accept the administrator prompt if it shows)…" -ForegroundColor Yellow
            Ejecutar winget install --id Git.Git -e --silent --accept-package-agreements --accept-source-agreements
            RecargarPath
            $g = Join-Path $env:ProgramFiles "Git\cmd"
            if (Test-Path (Join-Path $g "git.exe")) { $env:Path = "$g;$env:Path" }
            if (Existe git) { return }
        }
        # Sin winget (o si falló): Git portátil, sin administrador
        $dir = Join-Path $herramientas "mingit"
        if (-not (Test-Path (Join-Path $dir "cmd\git.exe"))) {
            Write-Host "⬇  Downloading portable Git (~50 MB)…" -ForegroundColor Yellow
            New-Item -ItemType Directory -Force -Path $dir | Out-Null
            $zip = Join-Path $herramientas "mingit.zip"
            Invoke-WebRequest -UseBasicParsing -Uri "https://github.com/git-for-windows/git/releases/download/v2.47.1.windows.1/MinGit-2.47.1-64-bit.zip" -OutFile $zip
            Expand-Archive -Force -Path $zip -DestinationPath $dir
            Remove-Item $zip -ErrorAction SilentlyContinue
        }
        $env:Path = "$dir\cmd;$env:Path"
        if (-not (Existe git)) { throw "Couldn't get Git. Install it by hand (https://git-scm.com/download/win) and run this again." }
    }

    try {
        Write-Host "`ncece-local-ai-run · installer" -ForegroundColor Cyan

        # 0) Smart App Control activado bloquea todo lo que se compila en el PC: se avisa antes de descargar nada.
        $sac = -1
        try { $sac = [int](Get-ItemPropertyValue -Path "HKLM:\SYSTEM\CurrentControlSet\Control\CI\Policy" -Name "VerifiedAndReputablePolicyState" -ErrorAction Stop) } catch {}
        if ($sac -eq 1) {
            Write-Host "✗ Windows Smart App Control is ON." -ForegroundColor Red
            Write-Host "  It blocks any program built on this PC (error 4551 / MSB8066), so cece-local-ai-run can't be"
            Write-Host "  built or opened while it's on. No installer can fix this: it's a Windows protection."
            Write-Host "  If you decide to turn it off: Start menu → search «Smart App Control» → Off, and run"
            Write-Host "  this command again. On recent Windows 11 (24H2 build 26100.8116 or later) it can be turned on again afterwards;"
            Write-Host "  on older ones, turning it back on needs a Windows reset."
            return
        }

        # 1) Git (hace falta para bajar el código); lo demás lo instala instalar.ps1
        ConseguirGit

        # 2) Código
        New-Item -ItemType Directory -Force -Path $raiz | Out-Null
        if ((Test-Path $src) -and -not (Test-Path (Join-Path $src ".git"))) { Remove-Item -Recurse -Force $src }   # descarga a medias de otra vez
        if (Test-Path (Join-Path $src ".git")) {
            Write-Host "⬇  Updating the code…"
            Ejecutar git -C $src fetch --depth 1 origin $rama
            if ($LASTEXITCODE -ne 0) { throw "Couldn't update the code from $repo" }
            Ejecutar git -C $src checkout -f FETCH_HEAD
        } else {
            Write-Host "⬇  Downloading the code…"
            Ejecutar git clone --depth 1 --branch $rama $repo $src
        }
        if ($LASTEXITCODE -ne 0) { throw "Couldn't download the code from $repo" }

        # 3) Compilar e instalar (tarda: compila el motor y llama.cpp)
        Write-Host "Building (it can take quite a few minutes)…"
        $a = @{}
        if ($env:CECE_BACKENDS) { $a.Backends = $env:CECE_BACKENDS }
        if ($env:CECE_NATIVO) { $a.Nativo = $true }
        $env:CECE_CODIGO_AL_DIA = "1"   # el código ya está al día: instalar.ps1 solo pone al día las herramientas
        Push-Location $src
        try { & (Join-Path $src "instalar.ps1") @a } finally { Pop-Location }   # sin dejarte dentro de la carpeta src
    } catch {
        Write-Host "✗ $($_.Exception.Message)" -ForegroundColor Red
    }
}
