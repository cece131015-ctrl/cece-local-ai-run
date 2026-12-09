# recortar (PowerShell): segundo paso de web_resumen; recibe el texto del paso anterior
[Console]::InputEncoding = [Text.Encoding]::UTF8
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$texto = [Console]::In.ReadToEnd()
if ($texto -match '^error:') { $texto.Trim(); exit 0 }
$n = 120
try { $p = ($env:CECE_ARGS | ConvertFrom-Json -ErrorAction Stop).palabras; if ($p) { $n = [int]$p } } catch {}
$palabras = @($texto -split '\s+' | Where-Object { $_ })
"($($palabras.Count) palabras; estas son las primeras $([Math]::Min($n, $palabras.Count)))"
($palabras | Select-Object -First $n) -join ' '
