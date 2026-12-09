# hora (PowerShell): fecha y hora del equipo
[Console]::InputEncoding = [Text.Encoding]::UTF8
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$null = [Console]::In.ReadToEnd()
Get-Date -Format "yyyy-MM-dd HH:mm:ss (dddd)"
