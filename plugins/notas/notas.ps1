# notas (PowerShell): guardar | leer, en la carpeta del usuario (CECE_CARPETA_USUARIO)
param([string]$Accion = "leer")
[Console]::InputEncoding = [Text.Encoding]::UTF8
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$entrada = [Console]::In.ReadToEnd()
$carpeta = if ($env:CECE_CARPETA_USUARIO) { $env:CECE_CARPETA_USUARIO } else { Join-Path $env:LOCALAPPDATA "cece-local-ai\UserAndChats" }
New-Item -ItemType Directory -Force -Path $carpeta | Out-Null
$archivo = Join-Path $carpeta "notas.txt"
if ($Accion -eq "guardar") {
    $texto = ""
    try { $texto = "$(($entrada | ConvertFrom-Json -ErrorAction Stop).texto)" } catch {}
    $texto = ($texto -replace '\s+', ' ').Trim()
    if (-not $texto) { "error: falta «texto»"; exit 0 }
    $linea = "$(Get-Date -Format 'yyyy-MM-dd HH:mm')  $texto"
    [IO.File]::AppendAllText($archivo, $linea + "`n", [Text.UTF8Encoding]::new($false))
    "Nota guardada."
} else {
    if (-not (Test-Path $archivo)) { "(todavía no hay notas)"; exit 0 }
    Get-Content -Path $archivo -Encoding UTF8 -Tail 50
}
