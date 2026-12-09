#!/usr/bin/env python3
"""Lee una página web (sin navegador) y devuelve su texto."""
import html, json, re, sys, urllib.request
for _f in (sys.stdin, sys.stdout, sys.stderr):  # UTF-8 también en Windows
    try: _f.reconfigure(encoding="utf-8", errors="replace")
    except Exception: pass

try:
    url = json.loads(sys.stdin.read() or "{}").get("url", "")
    if not url.startswith(("http://", "https://")):
        print("error: la dirección debe empezar por http:// o https://")
    else:
        req = urllib.request.Request(url, headers={"User-Agent": "cece-local-ai-run"})
        t = urllib.request.urlopen(req, timeout=15).read().decode("utf-8", "replace")
        t = re.sub(r"(?is)<(script|style|noscript)[^>]*>.*?</\1>", " ", t)
        t = html.unescape(re.sub(r"(?s)<[^>]+>", " ", t))
        print(re.sub(r"\s+", " ", t).strip())
except Exception as e:
    print("error:", e)
