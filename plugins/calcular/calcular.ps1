# calcular (PowerShell): DataTable.Compute, solo números y operadores
[Console]::InputEncoding = [Text.Encoding]::UTF8
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$entrada = [Console]::In.ReadToEnd()
$x = $entrada
try { $x = "$(($entrada | ConvertFrom-Json -ErrorAction Stop).expresion)" } catch {}
$x = $x.Replace(",", ".")
if (-not $x.Trim() -or $x -notmatch '^[0-9+\-*/%().\s]*$') { "error: solo números y + - * / % ( ) (^ no está disponible en esta versión)"; exit 0 }
try { [string](New-Object System.Data.DataTable).Compute($x, $null) } catch { "error: expresión mal escrita" }
