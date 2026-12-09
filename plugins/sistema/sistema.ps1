# sistema (PowerShell): información del equipo
[Console]::InputEncoding = [Text.Encoding]::UTF8
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$null = [Console]::In.ReadToEnd()
$os = Get-CimInstance Win32_OperatingSystem
$cpu = (Get-CimInstance Win32_Processor | Select-Object -First 1).Name
"Sistema: $($os.Caption) $($os.Version)"
"CPU: $cpu ($env:NUMBER_OF_PROCESSORS hilos)"
"RAM: {0:N1} GB libres de {1:N1} GB" -f ($os.FreePhysicalMemory / 1MB), ($os.TotalVisibleMemorySize / 1MB)
$unidad = Get-PSDrive -Name ($env:SystemDrive.TrimEnd(':'))
"Disco $($env:SystemDrive): {0:N1} GB libres de {1:N1} GB" -f ($unidad.Free / 1GB), (($unidad.Free + $unidad.Used) / 1GB)
