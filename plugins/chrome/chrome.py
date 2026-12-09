#!/usr/bin/env python3
"""IA en Chrome: la IA controla un Chrome propio (perfil aparte) por el puerto de depuración 9222. Solo biblioteca estándar.
Uso: python3 chrome.py <iniciar|abrir|leer|pestanas|clic|escribir>   (los argumentos llegan como JSON por la entrada estándar)"""
import base64, json, os, platform, shutil, socket, struct, subprocess, sys, tempfile, time, urllib.request
for _f in (sys.stdin, sys.stdout, sys.stderr):  # UTF-8 también en Windows
    try: _f.reconfigure(encoding="utf-8", errors="replace")
    except Exception: pass

PUERTO = int(os.environ.get("CECE_CHROME_PUERTO", "9222"))
BASE = f"http://127.0.0.1:{PUERTO}"


def http(ruta, metodo="GET"):
    req = urllib.request.Request(BASE + ruta, method=metodo)
    with urllib.request.urlopen(req, timeout=10) as r:
        return json.loads(r.read().decode("utf-8") or "null")


def hay_chrome():
    try:
        http("/json/version")
        return True
    except Exception:
        return False


def buscar_chrome():
    if os.environ.get("CECE_CHROME"):
        return os.environ["CECE_CHROME"]
    for c in ("google-chrome", "google-chrome-stable", "chromium", "chromium-browser", "chrome"):
        p = shutil.which(c)
        if p:
            return p
    for p in (r"C:\Program Files\Google\Chrome\Application\chrome.exe", r"C:\Program Files (x86)\Google\Chrome\Application\chrome.exe",
              "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"):
        if os.path.exists(p):
            return p
    return None


def iniciar():
    if hay_chrome():
        return "Chrome ya está listo."
    exe = buscar_chrome()
    if not exe:
        return "error: no encuentro Chrome (pon su ruta en CECE_CHROME)."
    perfil = os.path.join(tempfile.gettempdir(), "cece-chrome-perfil")
    args = [exe, f"--remote-debugging-port={PUERTO}", f"--user-data-dir={perfil}", "--no-first-run", "--no-default-browser-check"]
    if os.environ.get("CECE_CHROME_OCULTO"):
        args.append("--headless=new")
    subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for _ in range(40):
        time.sleep(0.5)
        if hay_chrome():
            return "Chrome iniciado (perfil aparte, sin tus sesiones)."
    return "error: Chrome no respondió en el puerto %d." % PUERTO


class WS:
    """Cliente WebSocket mínimo (texto) para el protocolo de Chrome."""
    def __init__(self, url):
        host, resto = url[5:].split("/", 1)
        h, p = host.split(":")
        self.s = socket.create_connection((h, int(p)), timeout=15)
        clave = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall(("GET /%s HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\n"
                        "Sec-WebSocket-Version: 13\r\n\r\n" % (resto, host, clave)).encode())
        cab = b""
        while b"\r\n\r\n" not in cab:
            cab += self.s.recv(1)
        if b" 101 " not in cab.split(b"\r\n")[0]:
            raise RuntimeError("Chrome rechazó la conexión (¿otra herramienta conectada a la pestaña?)")
        self.n = 0

    def enviar(self, texto):
        d = texto.encode()
        m = os.urandom(4)
        if len(d) < 126:
            cab = struct.pack("!BB", 0x81, 0x80 | len(d))
        elif len(d) < 65536:
            cab = struct.pack("!BBH", 0x81, 0x80 | 126, len(d))
        else:
            cab = struct.pack("!BBQ", 0x81, 0x80 | 127, len(d))
        self.s.sendall(cab + m + bytes(b ^ m[i % 4] for i, b in enumerate(d)))

    def _leer(self, n):
        b = b""
        while len(b) < n:
            c = self.s.recv(n - len(b))
            if not c:
                raise RuntimeError("conexión cerrada")
            b += c
        return b

    def recibir(self):
        datos = b""
        while True:
            b1, b2 = self._leer(2)
            ln = b2 & 0x7F
            if ln == 126:
                ln = struct.unpack("!H", self._leer(2))[0]
            elif ln == 127:
                ln = struct.unpack("!Q", self._leer(8))[0]
            d = self._leer(ln)
            op = b1 & 0x0F
            if op == 8:
                raise RuntimeError("conexión cerrada")
            if op in (1, 0):
                datos += d
                if b1 & 0x80:
                    return datos.decode("utf-8", "replace")

    def llamar(self, metodo, params=None):
        self.n += 1
        self.enviar(json.dumps({"id": self.n, "method": metodo, "params": params or {}}))
        while True:
            r = json.loads(self.recibir())
            if r.get("id") == self.n:
                if "error" in r:
                    raise RuntimeError(r["error"].get("message", "error de Chrome"))
                return r.get("result", {})


def pestana():
    ps = [p for p in http("/json") if p.get("type") == "page"]
    if not ps:
        ps = [http("/json/new?about:blank", "PUT")]
    return ps[0]


def evaluar(ws, js):
    r = ws.llamar("Runtime.evaluate", {"expression": js, "returnByValue": True, "awaitPromise": True})
    if "exceptionDetails" in r:
        return "error: " + r["exceptionDetails"].get("text", "fallo en la página")
    return r.get("result", {}).get("value")


def main():
    accion = sys.argv[1] if len(sys.argv) > 1 else ""
    try:
        args = json.loads(sys.stdin.read() or "{}")
    except Exception:
        args = {}
    if accion not in ("iniciar", "abrir", "leer", "pestanas", "clic", "escribir"):
        return "error: acción desconocida «%s» (usa iniciar, abrir, leer, pestanas, clic o escribir)" % accion
    if accion == "iniciar":
        return iniciar()
    if not hay_chrome():
        r = iniciar()
        if r.startswith("error"):
            return r
    if accion == "pestanas":
        return "\n".join("%s  %s" % (p.get("title", ""), p.get("url", "")) for p in http("/json") if p.get("type") == "page") or "(sin pestañas)"
    p = pestana()
    ws = WS(p["webSocketDebuggerUrl"])
    if accion == "abrir":
        url = args.get("url", "")
        if not url.startswith(("http://", "https://")):
            return "error: la dirección debe empezar por http:// o https://"
        ws.llamar("Page.enable")
        ws.llamar("Page.navigate", {"url": url})
        time.sleep(2.5)
        return "Abierto: " + str(evaluar(ws, "document.title"))
    if accion == "leer":
        t = evaluar(ws, "document.title + '\\n' + location.href + '\\n\\n' + document.body.innerText")
        return str(t)
    if accion == "clic":
        sel = json.dumps(args.get("selector", ""))
        return str(evaluar(ws, "(() => { const e = document.querySelector(%s); if (!e) return 'error: no encuentro ' + %s; e.click(); return 'clic hecho'; })()" % (sel, sel)))
    if accion == "escribir":
        sel, txt = json.dumps(args.get("selector", "")), json.dumps(args.get("texto", ""))
        return str(evaluar(ws, "(() => { const e = document.querySelector(%s); if (!e) return 'error: no encuentro ' + %s; e.focus(); e.value = %s; e.dispatchEvent(new Event('input', {bubbles: true})); return 'texto escrito'; })()" % (sel, sel, txt)))
    return "error: acción desconocida «%s»" % accion  # no se llega: se comprobó al principio


if __name__ == "__main__":
    try:
        print(main())
    except Exception as e:
        print("error:", e)
