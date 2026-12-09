# web (PowerShell): baja una página y devuelve su texto
[Console]::InputEncoding = [Text.Encoding]::UTF8
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$ProgressPreference = "SilentlyContinue"
try {
    $url = "$(([Console]::In.ReadToEnd() | ConvertFrom-Json -ErrorAction Stop).url)"
    if ($url -notmatch '^https?://') { "error: la dirección debe empezar por http:// o https://"; exit 0 }
    try { [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12 } catch {}
    $r = Invoke-WebRequest -UseBasicParsing -Uri $url -TimeoutSec 15 -UserAgent "cece-local-ai-run"
    # PowerShell 5.1 decodifica como Latin-1 si el servidor no dice la codificación: se leen los bytes y se usa la que diga
    # la cabecera, si no la página (<meta charset>) y, si no, UTF-8.
    $bytes = $r.RawContentStream.ToArray()
    $cs = $null
    if ("$($r.Headers['Content-Type'])" -match 'charset=["'']?([\w-]+)') { $cs = $Matches[1] }
    elseif ([Text.Encoding]::ASCII.GetString($bytes, 0, [Math]::Min(4096, $bytes.Length)) -match '<meta[^>]+charset=["'']?([\w-]+)') { $cs = $Matches[1] }
    $enc = [Text.Encoding]::UTF8
    if ($cs) { try { $enc = [Text.Encoding]::GetEncoding($cs) } catch {} }
    $t = $enc.GetString($bytes)
    $t = $t -replace '(?is)<(script|style|noscript)[^>]*>.*?</\1>', ' '
    $t = [System.Net.WebUtility]::HtmlDecode(($t -replace '(?s)<[^>]+>', ' '))
    ($t -replace '\s+', ' ').Trim()
} catch { "error: $($_.Exception.Message)" }
