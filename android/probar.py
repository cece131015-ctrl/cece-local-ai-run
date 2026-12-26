#!/usr/bin/env python3
"""📲 Prueba la app de Android como la usa una persona, en un Android virtual ya encendido (adb): la instala con Chrome desde la
página del ordenador (/app, la de panel/instalar.html), la abre desde ahí, la conecta, la actualiza desde ella misma y mira que
un enlace de otra web no la lleve a otro sitio sin preguntar.

    python3 probar.py --apk cece.apk --version 6.2.1 --nueva cece-99.apk --version-nueva 99.0.0

Hace de ordenador un servidor pequeño (puerto 8090; desde el Android virtual es 10.0.2.2).  Con FOTOS=1 deja las pantallas en el
registro, en base64.  Sale con 0 (bien), 1 (algo falla) o 3 (el Android virtual no va: no se pudo probar)."""
import argparse, base64, http.server, io, json, os, pathlib, re, subprocess, sys, threading, time, urllib.parse
import xml.etree.ElementTree as ET

AQUI = pathlib.Path(__file__).resolve().parent
PAQUETE = "io.github.cece131015.cece"
o = argparse.ArgumentParser()
for x in ("--apk", "--version", "--nueva", "--version-nueva"):
    o.add_argument(x, required=True)
o = o.parse_args()
apks = {"antes": (pathlib.Path(o.apk).read_bytes(), o.version), "despues": (pathlib.Path(o.nueva).read_bytes(), o.version_nueva)}
cual, vistas, fallos = "antes", [], 0


# ------------------------------------------------------------------ el «ordenador»
class Pc(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        u = urllib.parse.urlparse(self.path)
        ua = self.headers.get("User-Agent", "")
        vistas.append((self.server.server_port, self.path, (re.search(r"CeceAndroid/\S+", ua) or [""])[0]))
        tipo, cab, apk = "text/html; charset=utf-8", {}, apks[cual]
        if u.path == "/app":
            b = (AQUI.parent / "panel" / "instalar.html").read_bytes()
        elif u.path == "/movil":
            b = b"""<!doctype html><meta name=viewport content="width=device-width"><body style="background:#000;color:#fff;font:20px sans-serif">
<h1>CECE PAGE</h1><p id=c></p><button onclick="CeceApp.actualizar()" style="font-size:22px;padding:20px">UPDATE NOW</button>
<script>c.textContent = location.hash; fetch("/visto?con=" + encodeURIComponent(location.hash))</script>"""
        elif u.path == "/movil/app.json":
            tipo, b = "application/json", json.dumps({"hay": True, "version": apk[1], "bytes": len(apk[0])}).encode()
        elif u.path == "/movil/cece.apk":
            tipo, b, cab = "application/vnd.android.package-archive", apk[0], {"Content-Disposition": 'attachment; filename="cece.apk"'}
        elif u.path == "/movil/icono.svg":
            tipo, b = "image/svg+xml", b"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 96 96'><rect width='96' height='96' fill='#333'/></svg>"
        elif u.path in ("/visto", "/movil/hola"):
            tipo, b = "application/json", b'{"cece":true}'
        else:
            self.send_response(404)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        self.send_response(200)
        for k, v in {"Content-Type": tipo, "Content-Length": str(len(b)), **cab}.items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(b)

    do_HEAD = do_GET


for p in (8090, 8091):
    threading.Thread(target=http.server.ThreadingHTTPServer(("0.0.0.0", p), Pc).serve_forever, daemon=True).start()


# ------------------------------------------------------------------ el móvil
def adb(*a, t=60):
    return subprocess.run(["adb", *a], capture_output=True, timeout=t)


def shell(*a, t=60):
    return adb("shell", *a, t=t).stdout.decode("utf-8", "replace")


def pantalla():
    """Lo que se ve: [(texto, centro, nodo)]."""
    for _ in range(4):
        s = shell("uiautomator dump /sdcard/v.xml >/dev/null 2>&1; cat /sdcard/v.xml")
        i = s.find("<?xml")
        try:
            raiz = ET.fromstring(s[i:]) if i >= 0 else None
        except ET.ParseError:
            raiz = None
        if raiz is None:
            time.sleep(1)
            continue
        r = []
        for n in raiz.iter("node"):
            m = re.findall(r"\d+", n.get("bounds", ""))
            if len(m) == 4 and (n.get("text") or n.get("content-desc") or n.get("checkable") == "true"):
                r.append((n.get("text") or n.get("content-desc") or "", ((int(m[0]) + int(m[2])) // 2, (int(m[1]) + int(m[3])) // 2), n))
        return r
    return []


def foto(nombre):
    if not os.environ.get("FOTOS"):
        return
    try:
        from PIL import Image
        im = Image.open(io.BytesIO(adb("exec-out", "screencap", "-p").stdout)).convert("RGB")
        im.thumbnail((420, 900))
        b = io.BytesIO()
        im.save(b, "JPEG", quality=55)
        t = base64.b64encode(b.getvalue()).decode()
        for i in range(0, len(t), 3000):
            print(f"FOTO {nombre} {t[i:i + 3000]}")
    except Exception as e:  # noqa: BLE001
        print("sin foto:", e)


ALTO = int((re.findall(r"x(\d+)", shell("wm size")) or ["2400"])[-1])


def tocar(patrones, segundos=40, obligado=True, android=False, texto=False):
    """Toca lo primero que aparezca de la lista (en ese orden).  Devuelve su texto.  Con «android», solo botones de Android (el
    texto de la página dice lo mismo que ellos)."""
    fin = time.time() + segundos
    while time.time() < fin:
        v = pantalla()
        for p in patrones:
            for t, (x, y), n in v:
                if not re.fullmatch(p, t.strip(), re.I) or not (texto or n.get("class", "").endswith("Button") if android or texto else "true" in (n.get("clickable"), n.get("focusable"))):
                    continue
                if y > ALTO * 0.93:  # (más abajo de lo que se ve)
                    shell("input", "swipe", "500", str(int(ALTO * .7)), "500", str(int(ALTO * .3)), "400")
                    time.sleep(1)
                    break
                else:
                    shell("input", "tap", str(x), str(y))
                    print(f"   · toco «{t.strip()}»", flush=True)
                    time.sleep(1.5)
                    return t.strip()
        time.sleep(1)
    if obligado:
        print("   ✗ no aparece", patrones, "· se ve:", [t[:30] for t, _, _ in pantalla()][:14])
    return ""


def espera(f, segundos=40):
    fin = time.time() + segundos
    while time.time() < fin:
        if f():
            return True
        time.sleep(1)
    return False


def mira(nombre, bien, que=""):
    global fallos
    fallos += not bien
    print(f"{'✓' if bien else '✗'} {nombre}{'' if bien else ' · ' + str(que)}", flush=True)
    return bien


def version():
    m = re.search(r"versionName=(\S+)", shell("dumpsys", "package", PAQUETE))
    return m[1] if m else ""


def interruptor():
    """«Allow from this source»: lo enciende si está apagado y vuelve."""
    for _ in range(20):
        s = [n for n in pantalla() if n[2].get("checkable") == "true"]
        if s:
            if s[0][2].get("checked") != "true":
                shell("input", "tap", str(s[0][1][0]), str(s[0][1][1]))
                time.sleep(1.5)
            foto("permiso")
            # (según el Android, la pregunta de instalar sale sola encima, o hay que volver)
            if not espera(lambda: any(n.get("class", "").endswith("Button") and t in ("Install", "Update") for t, _, n in pantalla()), 6):
                shell("input", "keyevent", "4")
                time.sleep(2)
            return
        time.sleep(1)


def instalador(boton):
    """Lo que pregunta Android hasta que acaba de instalar.  Devuelve el orden en que lo preguntó."""
    orden, fin = [], time.time() + 150
    while time.time() < fin:
        t = tocar(["Download anyway", "Keep", "Settings", boton, "Install anyway", "Open", "Allow", "Continue", "Download"], 12, False, True)
        if not t:
            if version() == apks[cual][1]:
                break
            if not orden or time.time() > fin - 60:
                print("   · se ve:", [t[:30] for t, _, _ in pantalla()][:14])
                foto(f"{len(orden)}-espera")
            if orden and orden[-1] == "Download anyway":  # (el aviso «File downloaded · Open» dura poco: está en las notificaciones)
                shell("cmd statusbar expand-notifications")
                time.sleep(2)
                foto("notificaciones")
                tocar(["cece.*apk", "Download complete.*", "File downloaded.*"], 5, False, texto=True) or shell("cmd statusbar collapse")
            continue
        orden.append(t)
        foto(f"{len(orden)}-{t}")
        if t == "Settings":
            interruptor()
        if t.lower() == boton.lower() and espera(lambda: version() == apks[cual][1], 40):
            break
    return orden


# ------------------------------------------------------------------ la prueba
if adb("get-state").stdout.strip() != b"device":
    print("✗ no hay ningún Android conectado")
    sys.exit(3)
shell("settings put global window_animation_scale 0; settings put global transition_animation_scale 0; settings put global animator_duration_scale 0; svc power stayon true; wm dismiss-keyguard")
adb("uninstall", PAQUETE)
if "com.android.chrome" not in shell("pm list packages"):
    print("✗ este Android no tiene Chrome")
    sys.exit(3)
shell("pm grant com.android.chrome android.permission.POST_NOTIFICATIONS; am set-debug-app --persistent com.android.chrome; echo 'chrome --disable-fre --no-default-browser-check --no-first-run' > /data/local/tmp/chrome-command-line; am force-stop com.android.chrome")

print("1) Instalarla desde la página")
shell("am start -a android.intent.action.VIEW -d 'http://10.0.2.2:8090/app#c=123456' com.android.chrome")
mira("la página se abre en Chrome y dice qué versión hay", espera(lambda: any(f"Version {o.version} " in t for t, _, _ in pantalla()), 60), [t[:30] for t, _, _ in pantalla()][:14])
foto("pagina")
tocar(["Install"])
orden = instalador("Install")
print("   Android preguntó:", " → ".join(orden))
mira("queda instalada", version() == o.version, version() or "no está")
foto("instalada")

print("2) «Open Cece» en la página: la app se abre y se conecta")
vistas.clear()
shell("am start -a android.intent.action.VIEW -d 'http://10.0.2.2:8090/app#c=123456' com.android.chrome")
espera(lambda: any("Version" in t for t, _, _ in pantalla()), 30)
shell("input", "swipe", "500", str(int(ALTO * .8)), "500", str(int(ALTO * .2)), "300")
time.sleep(1)
tocar(["Open Cece"])
foto("abrir")
tocar(["Continue", "Open"], 4, False, True)
mira("antes de conectar, pregunta", espera(lambda: any("Connect to 10.0.2.2?" in t for t, _, _ in pantalla()), 30), [t[:30] for t, _, _ in pantalla()][:14])
mira("…y mientras, no abre nada", not any(p == "/movil" for _, p, _ in vistas), vistas)
foto("pregunta")
tocar(["Connect"], android=True)
mira("se conecta con el código y dice su versión", espera(lambda: any(p == "/visto?con=%23c%3D123456" and a == "CeceAndroid/" + o.version for _, p, a in vistas), 30), vistas)
foto("conectada")

print("3) Se actualiza desde ella misma")
cual = "despues"
tocar(["UPDATE NOW"])
orden = instalador("Update")
print("   Android preguntó:", " → ".join(orden))
mira("queda la nueva", version() == o.version_nueva, version())
vistas.clear()
shell(f"am start -n {PAQUETE}/.MainActivity")
mira("sigue conectada al mismo ordenador", espera(lambda: any(p == "/movil" and a == "CeceAndroid/" + o.version_nueva for _, p, a in vistas), 30), vistas)
foto("actualizada")

print("4) Un enlace de otra web")
vistas.clear()
shell("am start -a android.intent.action.VIEW -d 'cece://conectar?url=http%3A%2F%2F10.0.2.2%3A8091%2Fmovil'")
mira("pregunta antes de ir a otro ordenador", espera(lambda: any("Connect to 10.0.2.2?" in t for t, _, _ in pantalla()), 20), [t[:30] for t, _, _ in pantalla()][:14])
tocar(["Cancel"], android=True)
time.sleep(2)
mira("y si dices que no, no va", not any(p == 8091 for p, _, _ in vistas), vistas)
caidas = shell("logcat -d -b crash")
mira("no se ha cerrado sola", PAQUETE not in caidas, caidas[-1500:])
print("pruebas del móvil ·", "todo bien" if not fallos else f"{fallos} fallos")
sys.exit(1 if fallos else 0)
