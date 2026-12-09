# {{NOMBRE}} · {{HERRAMIENTA}} (PowerShell: viene con Windows; en Linux/macOS, pwsh) - plugin de cece-local-ai-run
# Entrada (stdin): JSON con los argumentos; en una cadena de pasos, la salida del paso anterior.  Salida: lo que escribas.
[Console]::InputEncoding = [Text.Encoding]::UTF8
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$entrada = [Console]::In.ReadToEnd()
$texto = $entrada
try {
    $datos = $entrada | ConvertFrom-Json -ErrorAction Stop
    if ($datos -is [pscustomobject] -and $datos.PSObject.Properties["texto"]) { $texto = "$($datos.texto)" }
} catch {}
Write-Output "PowerShell recibió: $($texto.Trim())"
