# Instalador de cece-local-ai-run para Windows, en una línea (PowerShell):
#
#   irm https://raw.githubusercontent.com/cece131015-ctrl/cece-local-ai-run/main/instalar-web.ps1 | iex
#
# Descarga Cece ya compilado (con Magnitude dentro) y, si hay una NVIDIA, la parte de CUDA: unos minutos, según tu conexión.
# Con $env:CECE_COMPILAR = "1" (o si la descarga falla) lo compila aquí, para tu CPU y tu gráfica: tarda bastante más.
# Entonces descarga el código y lo compila con instalar.ps1, que instala solo lo que falte (Git, Visual Studio Build Tools con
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

    function Bajar($url, $a, $sha, [switch]$Callado) {
        # 🔁 Si se corta la red (el Wi-Fi, el PC que se durmió…), espera y sigue por donde iba.  Y si se cierra todo, la próxima vez
        # también: lo bajado se guarda con el nombre de lo que es (el principio de su suma).
        $sha = "$sha".Trim()
        # (sin Get-FileHash: en un Windows PowerShell abierto desde PowerShell 7 no está)
        $suma = {
            param($f)
            $x = [Security.Cryptography.SHA256]::Create()
            $leer = [IO.File]::OpenRead((Resolve-Path -LiteralPath $f).ProviderPath)
            try { [BitConverter]::ToString($x.ComputeHash($leer)) -replace "-", "" } finally { $leer.Dispose(); $x.Dispose() }
        }
        $parte = if ($sha.Length -ge 12) { "$a.$($sha.Substring(0, 12)).parte" } else { "$a.parte" }
        if (-not $sha) { Remove-Item $parte -ErrorAction SilentlyContinue }
        Remove-Item $a -ErrorAction SilentlyContinue
        $antes = $ErrorActionPreference
        $ErrorActionPreference = "Continue"   # (curl escribe su progreso por stderr)
        $barra = if ($Callado) { "-s" } else { "-#" }
        $llevaba = if (Test-Path $parte) { (Get-Item $parte).Length } else { 0 }
        if ($llevaba -gt 0 -and -not $Callado) { Write-Host "  ($([int]($llevaba / 1MB)) MB were already here: going on from there)" -ForegroundColor DarkGray }
        $parado = 0
        $avisado = $false
        $sin_nombre = 0
        $de_cero = $false
        try {
            while ($true) {
                if ($sha -and $llevaba -gt 0 -and (& $suma $parte) -eq $sha) { break }   # (ya estaba entero)
                # (6: no encuentra el servidor.  Si lo que falla es el DNS del router, y no Internet, se pregunta a otro)
                $mas = @()
                if ($sin_nombre -ge 2 -and $sin_nombre % 2 -eq 0) { $mas += "--doh-url", "https://1.1.1.1/dns-query" }
                if ($parado -ge 2 -and $parado % 2 -eq 1) { $mas += "--http1.1" }
                # 🤫 Sin red, primero se pregunta sin ruido si ya ha vuelto (curl escribiría un error cada vez).
                $rc = 0
                if ($parado -gt 0 -and $parado % 3 -ne 0) {   # (una de cada tres, sin preguntar: por si el servidor no contesta a eso)
                    & curl.exe -s -I -L --connect-timeout 15 --max-time 30 @mas -o "$parte.nada" $url
                    $rc = $LASTEXITCODE
                    Remove-Item "$parte.nada" -ErrorAction SilentlyContinue
                }
                if ($rc -notin 5, 6, 7, 16, 18, 28, 35, 52, 55, 56, 92) {
                    & curl.exe -fL $barra -C - --connect-timeout 15 --speed-limit 1000 --speed-time 20 --keepalive-time 15 @mas -o $parte $url
                    $rc = $LASTEXITCODE
                }
                if ($rc -eq 0) { break }
                $lleva = if (Test-Path $parte) { (Get-Item $parte).Length } else { 0 }
                if ($rc -eq 33 -or ($rc -eq 22 -and $lleva -gt 0 -and $parado -ge 2 -and -not $de_cero)) {   # (no sabe seguir, o lo que había no era de aquí)
                    if ($de_cero) { return $false }
                    $de_cero = $true
                    Remove-Item $parte -ErrorAction SilentlyContinue
                    $llevaba = 0
                    continue
                }
                if ($lleva -gt $llevaba) { $parado = 0; $avisado = $false } else { $parado++ }
                $llevaba = $lleva
                if ($rc -eq 6) { $sin_nombre++ } else { $sin_nombre = 0 }
                # (22: el servidor dice que no está, o falla; 23: no se puede escribir)
                if ($rc -eq 23 -or ($Callado -and $rc -eq 22) -or $parado -ge $(if ($Callado -or $rc -eq 22) { 4 } else { 60 })) { return $false }
                # Un corte suelto no se cuenta: sigue y ya está.  Si dura, se dice una vez (y otra de vez en cuando).
                if (-not $Callado -and (($parado -ge 2 -and -not $avisado) -or ($parado -gt 2 -and $parado % 12 -eq 0))) {
                    $avisado = $true
                    Write-Host "  There's no Internet right now: $([int]($lleva / 1MB)) MB are saved and the download goes on by itself when it's back" -ForegroundColor Yellow
                }
                $pausas = 1, 2, 3, 5, 10, 15, 20, 30
                Start-Sleep -Seconds $pausas[[Math]::Min($parado, 7)]
            }
        } finally { $ErrorActionPreference = $antes }
        if ($sha -and (& $suma $parte) -ne $sha) {
            Write-Host "  (the download of $(Split-Path $a -Leaf) is damaged)" -ForegroundColor Yellow
            Remove-Item $parte -ErrorAction SilentlyContinue
            return $false
        }
        # (se queda también a medias hasta que acabe todo: si se cierra la ventana, la próxima vez no se vuelve a bajar)
        try { New-Item -ItemType HardLink -Path $a -Target $parte -ErrorAction Stop | Out-Null } catch { Move-Item -Force $parte $a }
        return $true
    }
    function Sacar($zip, $a, $solo) {
        New-Item -ItemType Directory -Force -Path $a | Out-Null
        if ($solo) { & "$env:SystemRoot\System32\tar.exe" -xf $zip -C $a $solo } else { & "$env:SystemRoot\System32\tar.exe" -xf $zip -C $a }
        $bien = $LASTEXITCODE -eq 0
        Remove-Item $zip -ErrorAction SilentlyContinue
        return $bien
    }
    # 🎯 Para qué lo vas a usar (tres cosas como mucho): solo la primera vez y con alguien delante.  Con Start-Process habla con esta misma
    # ventana, aunque el instalador se haya lanzado con «irm … | iex».
    function PreguntarUso {
        $exe = Join-Path $raiz "bin\cece-local-ai-run.exe"
        if ($env:CECE_SIN_PREGUNTAR -or $env:CECE_REABRIR_APP -or $env:CI -or -not (Test-Path $exe)) { return }
        try { Start-Process -FilePath $exe -ArgumentList "quiz", "--primera" -NoNewWindow -Wait } catch {}
    }

    # 📦 Lo de CUDA pesa mucho (más de 500 MB) y casi nunca cambia: si lo que hay puesto salió de esta misma descarga, no se baja otra vez.
    # (en bin\piezas.txt: qué es, la suma de su descarga y cuánto ocupa su archivo)
    function YaPuesto($que, $sha, $archivo) {
        $f = Get-Item (Join-Path $raiz "bin\$archivo") -ErrorAction SilentlyContinue
        if (-not $f -or -not $sha) { return $false }
        return @(Get-Content (Join-Path $raiz "bin\piezas.txt") -ErrorAction SilentlyContinue) -contains "$que $sha $($f.Length)"
    }

    $estado = @{ instalado = $false }
    function InstalarHecho {
        $web = "https://github.com/cece131015-ctrl/cece-local-ai-run/releases/download/prebuilt"
        if (-not (Existe curl.exe) -or -not (Test-Path "$env:SystemRoot\System32\tar.exe")) { return $false }
        $reloj = [Diagnostics.Stopwatch]::StartNew()
        $tmp = Join-Path $raiz "descarga"
        # 💤 Que el PC no se duerma mientras descarga (con la batería, Windows puede hacerlo igual).
        try {
            Add-Type -Namespace Cece -Name Energia -MemberDefinition '[DllImport("kernel32.dll")] public static extern uint SetThreadExecutionState(uint e);' -ErrorAction Stop
            [Cece.Energia]::SetThreadExecutionState([uint32]2147483649) | Out-Null
        } catch {}
        # (lo que quedó a medias la otra vez se aprovecha: ver Bajar)
        function Limpiar { Get-ChildItem $tmp -ErrorAction SilentlyContinue | Where-Object { $_.Name -notlike "*.parte" -or $_.LastWriteTime -lt (Get-Date).AddDays(-7) } | Remove-Item -Recurse -Force -ErrorAction SilentlyContinue }
        Limpiar
        New-Item -ItemType Directory -Force -Path $tmp | Out-Null
        $bien = $false
        try {
            Write-Host "⬇  Downloading Cece, ready to use (engines and Cece Gigant Model Motor included)…"
            $hay = $false
            foreach ($i in 1..4) {   # (mientras se publica una versión nueva, el archivo falta un momento)
                if (Bajar "$web/cece-windows-x64.zip.sha256" "$tmp\sha" "" -Callado) {
                    $sha = ((Get-Content "$tmp\sha" -Raw) -split "\s+")[0]
                    if (Bajar "$web/cece-windows-x64.zip" "$tmp\cece.zip" $sha) { $hay = $true; break }
                }
                Start-Sleep 15
            }
            if (-not $hay -or -not (Sacar "$tmp\cece.zip" "$tmp\cece")) { return $false }
            $bin = "$tmp\cece\bin"
            $de = Get-Content "$tmp\cece\windows.json" -Raw | ConvertFrom-Json

            # 🎮 Con una NVIDIA: CUDA (la compilan los autores de llama.cpp para esta misma versión).
            $gpus = @()
            try { $gpus = @(Get-CimInstance Win32_VideoController | ForEach-Object { $_.Name }) } catch {}
            # (muchos portátiles apagan la NVIDIA con la batería y Windows deja de verla: su driver sigue ahí)
            $apagada = -not ($gpus -match "NVIDIA") -and (Test-Path "$env:SystemRoot\System32\nvcuda.dll")
            if ($apagada) {
                Write-Host "  Your NVIDIA is off now (laptops do it on battery): I install CUDA anyway. Plug in the charger to use it." -ForegroundColor Yellow
            }
            if (($gpus -match "NVIDIA") -or $apagada -or $env:CECE_PRUEBA_NVIDIA) {
                $piezas = @()
                $cuda = YaPuesto "cuda" $de.cuda.sha256 "ggml-cuda.dll"
                if ($cuda) {
                    Write-Host "⚡ CUDA for your NVIDIA is already here: it isn't downloaded again." -ForegroundColor Green
                    $piezas += "cuda $($de.cuda.sha256) $((Get-Item (Join-Path $raiz "bin\ggml-cuda.dll")).Length)"
                } else {
                    Write-Host "⬇  Downloading CUDA for your NVIDIA…"
                    $cuda = (Bajar $de.cuda.url "$tmp\cuda.zip" $de.cuda.sha256) -and (Sacar "$tmp\cuda.zip" $bin "ggml-cuda.dll")
                    if ($cuda) { $piezas += "cuda $($de.cuda.sha256) $((Get-Item "$bin\ggml-cuda.dll").Length)" }
                }
                if ($cuda) {
                    # Sus bibliotecas: las del CUDA Toolkit o las de otra instalación de Cece, si están; si no, se bajan.
                    $dll = "cudart64_13.dll", "cublas64_13.dll", "cublasLt64_13.dll"
                    $sitios = @(Join-Path $raiz "bin")
                    $sitios += @([Environment]::GetEnvironmentVariables("Machine").GetEnumerator() | Where-Object { $_.Key -like "CUDA_PATH*" } | ForEach-Object { "$($_.Value)\bin" })
                    $de_aqui = $sitios | Where-Object { $s = $_; @($dll | Where-Object { Test-Path "$s\$_" }).Count -eq 3 } | Select-Object -First 1
                    if ($de_aqui) { foreach ($d in $dll) { Copy-Item "$de_aqui\$d" $bin -Force } }
                    else {
                        Write-Host "⬇  Downloading the CUDA libraries (426 MB, only the first time)…"
                        if (-not ((Bajar $de.cudart.url "$tmp\cudart.zip" $de.cudart.sha256) -and (Sacar "$tmp\cudart.zip" $bin))) {
                            Remove-Item "$bin\ggml-cuda.dll" -ErrorAction SilentlyContinue
                            Write-Host "⚠ Without the CUDA libraries your NVIDIA goes with Vulkan." -ForegroundColor Yellow
                        }
                    }
                    # ⚡ ik_llama.cpp con CUDA, si ya está publicado para esta CPU y esta generación de NVIDIA.
                    $cpu = "$(& "$bin\cece-local-ai-run.exe" __cpu-ik)".Trim()
                    if ($apagada) { $gpus += @(Get-PnpDevice -Class Display -ErrorAction SilentlyContinue | ForEach-Object { $_.FriendlyName }) }
                    $gen = switch -Regex ("$($gpus -match 'NVIDIA' | Select-Object -First 1)") {
                        "Quadro RTX"                              { "rtx20"; break }   # (antes: hay una Quadro RTX 4000)
                        "\bAda\b"                                 { "rtx40"; break }   # (y una RTX 5000 Ada)
                        "Blackwell|RTX\s*50\d\d"                 { "rtx50"; break }
                        "RTX\s*40\d\d"                           { "rtx40"; break }
                        "RTX\s*30\d\d|RTX\s*A\d{3,4}|RTX\s*2050" { "rtx30"; break }
                        "RTX\s*20\d\d|GTX\s*16\d\d"            { "rtx20"; break }
                        default                                   { "" }
                    }
                    if ($gen -and $cpu -in "avx2", "avx512") {
                        $ik = "ik-cuda-$gen-$cpu-windows-x64.zip"
                        # Solo si es de la misma version que espera el programa (tras cambiar de version, tarda unas horas en estar).
                        $quiere = "$(& "$bin\cece-local-ai-run.exe" __ik 2>$null)".Trim()
                        $hay = ""
                        if (Bajar "$web/$($ik -replace '\.zip$', '.txt')" "$tmp\ikv" "" -Callado) { $hay = "$(Get-Content "$tmp\ikv" -Raw)".Trim() }
                        if ($quiere -match '^[0-9a-f]{7}$' -and $hay -and -not $hay.StartsWith($quiere)) {
                            Write-Host "⚠ ik_llama.cpp for your NVIDIA isn't published yet for this version (it takes about 2 hours)." -ForegroundColor Yellow
                            Write-Host "  Meanwhile it uses the CPU, and Cece Gigant Model Motor uses your graphics card. Run this installer again later to add it."
                        } elseif (Bajar "$web/$ik.sha256" "$tmp\sha" "" -Callado) {
                            $sha = ((Get-Content "$tmp\sha" -Raw) -split "\s+")[0]
                            if (YaPuesto "ik" $sha "cece-ik-servidor-cuda.exe") {
                                Write-Host "⚡ ik_llama.cpp for your NVIDIA is already here too." -ForegroundColor Green
                                $piezas += "ik $sha $((Get-Item (Join-Path $raiz "bin\cece-ik-servidor-cuda.exe")).Length)"
                            } elseif ((Bajar "$web/$ik" "$tmp\ik.zip" $sha) -and (Sacar "$tmp\ik.zip" $bin)) { $piezas += "ik $sha $((Get-Item "$bin\cece-ik-servidor-cuda.exe").Length)" }
                        }
                    }
                } else { Write-Host "⚠ Couldn't download CUDA: your NVIDIA goes with Vulkan." -ForegroundColor Yellow }
                if ($piezas.Count) { Set-Content (Join-Path $bin "piezas.txt") $piezas -Encoding ASCII }
            }
            Write-Host "⚡ Downloaded in $([int]$reloj.Elapsed.TotalSeconds) s: installing…" -ForegroundColor Green
            Push-Location "$tmp\cece"
            try { & "$tmp\cece\instalar.ps1" -Hecho $bin | Out-Host } finally { Pop-Location }
            if (-not (Test-Path "$tmp\cece\instalado")) {
                Write-Host "✗ Not installed: see the message above, and run the installer again." -ForegroundColor Red
                return $true   # (compilarlo aquí no lo arreglaría)
            }
            $bien = $true
            $estado.instalado = $true
            Write-Host "⏱  Installed in $([math]::Round($reloj.Elapsed.TotalMinutes, 1)) minutes" -ForegroundColor Green
            return $true
        } finally {
            if ($bien) { Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue } else { Limpiar }
            try { [Cece.Energia]::SetThreadExecutionState([uint32]2147483648) | Out-Null } catch {}
        }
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

        # 0) ⚡ Ya compilado: lo publica GitHub Actions en la versión «prebuilt», después de pasar por las pruebas.
        $x64 = ($env:PROCESSOR_ARCHITECTURE -eq "AMD64") -and ($env:PROCESSOR_ARCHITEW6432 -ne "ARM64")
        if ($x64 -and -not ($env:CECE_COMPILAR -or $env:CECE_BACKENDS -or $env:CECE_NATIVO -or $env:CECE_RAMA)) {
            if (InstalarHecho) { if ($estado.instalado) { PreguntarUso }; return }
            if ($env:CECE_EN_SILENCIO) { Write-Host "✗ Couldn't get the ready-made version: another time."; return }   # (compilar por detrás, no)
            Write-Host "⚠ Couldn't use the ready-made version: building it here instead (this takes much longer)." -ForegroundColor Yellow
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
