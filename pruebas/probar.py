#!/usr/bin/env python3
"""Pruebas de cece-local-ai-run en Windows, macOS y Linux (las lanza .github/workflows/pruebas.yml).

    python pruebas/probar.py [--programa RUTA] [--repo .] [--modelos CARPETA] [--nucleo CARPETA]

Solo usa la biblioteca estándar de Python.  Usa una carpeta de datos nueva con un espacio y una «é» en el nombre, para
probar también las rutas.  --modelos: carpeta con los GGUF de prueba (rama datos-pruebas); --nucleo: carpeta donde se
compilaron las herramientas del núcleo (cmake -S nucleo -DCECE_NUCLEO_HERRAMIENTAS=ON).
"""
import argparse, functools, http.server, json, os, pathlib, platform, re, shlex, shutil, signal, socket, struct, subprocess, sys, tempfile, threading, time, urllib.parse, urllib.request

for _f in (sys.stdout, sys.stderr):  # en Windows la consola de Python va en cp1252 y no sabe escribir ✓, ñ...
    try:
        _f.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass

WIN = os.name == "nt"
MAC = sys.platform == "darwin"
CI = bool(os.environ.get("GITHUB_ACTIONS"))
fallos, avisos, hechas = [], [], 0


def anotar(tipo, msg):
    msg = msg.replace("\r", "").replace("\n", " ⏎ ")[:900]
    print(f"::{tipo}::{msg}" if CI else f"[{tipo}] {msg}", flush=True)


def grupo(titulo):
    print(f"::group::{titulo}" if CI else f"\n===== {titulo}", flush=True)


def fin_grupo():
    if CI:
        print("::endgroup::", flush=True)


def correr(cmd, entrada=None, timeout=900, env=None, cwd=None):
    try:
        p = subprocess.run(cmd, input=entrada.encode("utf-8") if entrada is not None else None, stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, timeout=timeout, env=env, cwd=cwd)
        return p.returncode, p.stdout.decode("utf-8", "replace")
    except subprocess.TimeoutExpired as e:
        return 124, (e.output or b"").decode("utf-8", "replace") + f"\n[se pasó de {timeout} s]"
    except OSError as e:
        return 127, f"[no se pudo ejecutar: {e}]"


def comprobar(nombre, rc, salida, rc_esperado=0, espera=(), no_espera=(), opcional=False):
    global hechas
    hechas += 1
    falta = [e for e in espera if e not in salida]
    sobra = [e for e in no_espera if e in salida]
    ok = (rc_esperado is None or rc == rc_esperado) and not falta and not sobra
    grupo(("✓ " if ok else "✗ ") + nombre)
    print(salida[-6000:])
    fin_grupo()
    if not ok:
        motivo = f"{nombre}: código {rc} (esperado {rc_esperado})" + (f" · falta {falta}" if falta else "") + (f" · sobra {sobra}" if sobra else "")
        motivo += " · " + " | ".join(l for l in salida.strip().splitlines()[-8:])
        (avisos if opcional else fallos).append(nombre)
        anotar("warning" if opcional else "error", motivo)
    return ok


def prog(args, **kw):
    return correr([PROGRAMA] + args + ["--sin-color"], **{"env": ENV, **kw})


def p(nombre, args, espera=(), rc=0, entrada=None, timeout=900, no_espera=(), opcional=False):
    c, s = prog(args, entrada=entrada, timeout=timeout)
    comprobar(nombre, c, s, rc, espera, no_espera, opcional)
    return s


def png_prueba(ruta, ancho=64, alto=48):
    """Un PNG pequeño con un degradado (para la prueba de visión)."""
    import struct, zlib
    filas = b"".join(b"\x00" + bytes((x * 4 % 256, y * 5 % 256, (x + y) * 3 % 256) [i % 3] for x in range(ancho) for i in range(3))
                     for y in range(alto))
    trozo = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    pathlib.Path(ruta).write_bytes(b"\x89PNG\r\n\x1a\n" + trozo(b"IHDR", struct.pack(">IIBBBBB", ancho, alto, 8, 2, 0, 0, 0)) +
                                   trozo(b"IDAT", zlib.compress(filas)) + trozo(b"IEND", b""))


def probar_equipo(env):
    """🖥 El control del equipo de este sistema de verdad: captura de la pantalla y el ratón (Linux con una pantalla
    virtual Xvfb; Windows con su escritorio; en macOS hacen falta permisos que la CI no tiene: solo aviso)."""
    xvfb = None
    env = dict(env)
    sistema = platform.system()
    if sistema == "Linux":
        if not shutil.which("Xvfb"):
            comprobar("equipo: captura y ratón (Linux)", 0, "sin Xvfb", 0, ["no se prueba"], opcional=True)
            return
        pantalla = ":%d" % (80 + os.getpid() % 9)
        xvfb = subprocess.Popen(["Xvfb", pantalla, "-screen", "0", "1600x900x24"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1.5)
        env["DISPLAY"] = pantalla
        env.pop("WAYLAND_DISPLAY", None)
    try:
        c, s = correr([PROGRAMA, "__probar-equipo", "--accion", "--sin-color"], timeout=120, env=env)
        import ctypes.util
        sin_xtst = sistema == "Linux" and not ctypes.util.find_library("Xtst")  # (sin libXtst no hay ratón por X11)
        comprobar(f"equipo: captura de la pantalla y ratón ({sistema})", c, s, 0, ["EQUIPO: captura bien", "EQUIPO: ratón bien"],
                  ["MAL"], opcional=sistema != "Linux" or sin_xtst)
        # 👓 La pantalla en texto (UI Automation en Windows, Accesibilidad en macOS, OCR): que no falle ni se cuelgue.
        c, s = correr([PROGRAMA, "__probar-equipo", "--leer", "--sin-color"], timeout=180, env=env)
        comprobar(f"equipo: la pantalla en texto ({sistema})", c, s, 0, ["VISTA:"], opcional=sistema == "Darwin")
    finally:
        if xvfb:
            xvfb.terminate()
            xvfb.wait()


def probar_agente(env):
    """🤖 Modo agente en la terminal: terminal, archivos en cualquier carpeta, captura (con pantalla virtual si hay Xvfb),
    ratón, teclado, ventanas y una pregunta al usuario.  Sin pedir permiso para nada."""
    import ia_falsa
    xvfb = None
    env = dict(env)
    if platform.system() == "Linux" and shutil.which("Xvfb"):
        pantalla = ":%d" % (90 + os.getpid() % 9)
        xvfb = subprocess.Popen(["Xvfb", pantalla, "-screen", "0", "1600x900x24"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1.5)
        env["DISPLAY"] = pantalla
        env.pop("WAYLAND_DISPLAY", None)
    try:
        c, s = correr([PROGRAMA, "agente", "openai:modelo-agente", "--sin-color"], entrada="haz la tarea\nazul\n/salir\n", timeout=300, env=env)
        f = pathlib.Path(ia_falsa.CARPETA_AGENTE) / "sub" / "agente-prueba.txt"
        s += "\narchivo: " + (f.read_text(encoding="utf-8") if f.is_file() else "(no está)")
        registro = list((pathlib.Path(env["CECE_HOME"]) / "UserAndChats" / "agente").glob("registro-*.txt"))
        s += "\nregistro: " + (registro[0].read_text(encoding="utf-8") if registro else "(no está)")
        comprobar("agente: controla el equipo sin pedir permiso (terminal, archivos, ratón, teclado, preguntar)", c, s, 0,
                  ["Agent mode", "Ctrl+C", "corner", "terminado", "The user's answer: azul", "archivo: adiós mundo",
                   "hola-agente-42", "teclado", "Step 1 (raton)", "leer_pantalla"], ["¿Ejecutarla?"])
        # 🛡️ permissions admin con sudo (usuario normal, con sudo sin contraseña y en una terminal, como en GitHub).
        if platform.system() == "Linux" and os.geteuid() != 0 and shutil.which("script") and \
                subprocess.run(["sudo", "-n", "true"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0:
            orden = " ".join(shlex.quote(str(x)) for x in [PROGRAMA, "agente", "openai:modelo-admin", "--permissions", "admin", "--sin-color"])
            c3, s3 = correr(["script", "-qec", orden, "/dev/null"], entrada="hazlo\n/salir\n", timeout=120, env=env)
            comprobar("agente con permissions admin: órdenes de administrador sin preguntar", c3, s3, 0,
                      ["ADMINISTRATOR", "exit code 0 (administrator)", "terminado · exit code 0 (administrator) 0"], ["Allow it?"])
        # 🔐 permissions ask: pregunta antes de cada acción (sí al terminal, no a escribir el archivo, sí a lo demás).
        f.unlink(missing_ok=True)
        c2, s2 = correr([PROGRAMA, "agente", "openai:modelo-agente", "--permissions", "ask", "--sin-color"],
                        entrada="haz la tarea\ny\nn\ny\ny\ny\ny\nazul\n/salir\n", timeout=300, env=env)
        s2 += "\narchivo: " + ("está" if f.is_file() else "(no está)")
        comprobar("agente con permissions ask: pide permiso y respeta el no", c2, s2, 0,
                  ["It asks you before each action", "The AI wants to use terminal", "hola-agente-42", "didn't allow «escribir_archivo»",
                   "terminado", "archivo: (no está)"], ["The AI wants to use pantalla", "The AI wants to use leer_archivo"])
        if xvfb:
            comprobar("agente: ve la pantalla (captura PNG enviada al modelo con visión)", c, s, 0, ["imagenes=1", "Screenshot of 1280x720"])
    finally:
        if xvfb:
            xvfb.terminate()
            xvfb.wait()


PAGINA_PRUEBA = """<!doctype html><html><head><meta charset="utf-8"><title>Página de prueba</title></head>
<body style="font-family:sans-serif;margin:30px;font-size:18px">
<h2>Página de prueba</h2>
<label for="nombre">Tu nombre</label> <input id="nombre">
<button id="b" onclick="document.getElementById('saludo').textContent='Hola, '+document.getElementById('nombre').value">Saludar</button>
<p id="saludo">(nadie)</p>
<p><a href="#otra">Otra sección</a></p>
<script>document.getElementById('nombre').addEventListener('keydown',e=>{if(e.key==='Enter')document.getElementById('b').click()})</script>
</body></html>"""


def probar_navegador(env):
    """🌐 El navegador del agente (Chrome/Edge/Chromium por CDP, oculto): abrir, leer, escribir, pulsar, Enter, js,
    pestañas; y 👓 el OCR con su captura (Windows.Media.Ocr, Vision en macOS, tesseract en Linux)."""
    env = dict(env)
    env["CECE_NAVEGADOR_OCULTO"] = "1"
    tmp = tempfile.mkdtemp(prefix="cece-nav-")
    pagina = pathlib.Path(tmp) / "prueba.html"
    pagina.write_text(PAGINA_PRUEBA, encoding="utf-8")
    png = pathlib.Path(tmp) / "pagina.png"
    c, s = correr([PROGRAMA, "__probar-navegador", str(pagina), "--png", str(png), "--sin-color"], timeout=300, env=env)
    sin = "no encuentro Chrome" in s or "can't find Chrome" in s
    comprobar("navegador del agente: abrir, escribir, pulsar, Enter, js y pestañas (Chrome por CDP)", c, s, 0,
              ["NAVEGADOR BIEN", "Hola, Cece", "Hola, Mundo", "captura PNG: bien"], ["NAVEGADOR MAL"], opcional=sin)
    if not png.is_file():
        return
    c, s = correr([PROGRAMA, "__probar-ocr", str(png), "--espera", "hola, mundo", "--sin-color"], timeout=180, env=env)
    sin_ocr = any(x in s for x in ("falta tesseract", "SIN-IDIOMA", "no hay ningún idioma", "OCR: "))
    comprobar("OCR: lee el texto de una captura («Hola, Mundo»)", c, s, 0, ["OCR BIEN"], opcional=sin_ocr or MAC)
    # (el texto dentro de un botón con borde es lo más difícil para tesseract: si falla, solo aviso)
    c, s = correr([PROGRAMA, "__probar-ocr", str(png), "--espera", "saludar", "--sin-color"], timeout=180, env=env)
    comprobar("OCR: lee el texto de un botón con borde («Saludar»)", c, s, 0, ["OCR BIEN"], opcional=True)


def probar_claves_api(env):
    """🔑 API keys: with --clave the server asks for a key; keys made in the panel (or `api-keys create`) also work, with
    Bearer or x-api-key; none, a wrong one or a revoked one don't.  The list never has the key nor its hash."""
    import socket, urllib.request, urllib.error
    rc, s = correr([PROGRAMA, "api-keys", "create", "cli", "test"], env=env)
    m = re.search(r"id ([0-9a-f]{12})", s)
    comprobar("api-keys create (CLI)", rc, s, 0, ["New API key", "cece-"])
    rc, s2 = correr([PROGRAMA, "api-keys", "list"], env=env)
    comprobar("api-keys list", rc, s2, 0, ["cli test", "cece-"], no_espera=[re.search(r"cece-[0-9a-f]{40}", s).group(0)] if re.search(r"cece-[0-9a-f]{40}", s) else [])
    if m:
        p("api-keys revoke", ["api-keys", "revoke", m.group(1)], ["revoked"])
    with socket.socket() as so:
        so.bind(("127.0.0.1", 0))
        puerto = so.getsockname()[1]
    base = f"http://127.0.0.1:{puerto}"
    proc = subprocess.Popen([PROGRAMA, "serve", "--port", str(puerto), "--clave", "secreto-de-prueba", "--sin-revisar", "--sin-color", "--no-phone"],
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
    reg = []
    threading.Thread(target=lambda: reg.extend(l.decode("utf-8", "replace") for l in proc.stdout), daemon=True).start()

    def pedir(ruta, cuerpo=None, cab=None):
        q = urllib.request.Request(base + ruta, data=json.dumps(cuerpo).encode() if cuerpo is not None else None,
                                   method="POST" if cuerpo is not None else "GET", headers=dict({"Content-Type": "application/json"}, **(cab or {})))
        try:
            with urllib.request.urlopen(q, timeout=60) as r:
                t = r.read().decode("utf-8", "replace")
                try:
                    return r.status, json.loads(t)
                except Exception:  # noqa: BLE001
                    return r.status, t
        except urllib.error.HTTPError as e:
            return e.code, e.read().decode("utf-8", "replace")
        except Exception as e:  # noqa: BLE001
            return 0, str(e)
    try:
        for _ in range(120):
            if pedir("/health")[0] == 200:
                break
            time.sleep(0.5)
        c, html = pedir("/")
        m = re.search(r'const TOKEN = "([^"]+)"', html if isinstance(html, str) else "")
        tok = {"X-Cece-Token": m.group(1) if m else ""}
        c1, _ = pedir("/v1/models")
        c2, _ = pedir("/v1/models", cab={"Authorization": "Bearer secreto-de-prueba"})
        c, k = pedir("/api/claves-api", {"nombre": "prueba"}, cab=tok)
        clave = k.get("clave", "") if isinstance(k, dict) else ""
        c3, _ = pedir("/v1/models", cab={"Authorization": "Bearer " + clave})
        c4, _ = pedir("/v1/models", cab={"x-api-key": clave})
        c5, _ = pedir("/v1/models", cab={"Authorization": "Bearer cece-" + "0" * 40})
        comprobar("api keys: --clave and a panel key (Bearer and x-api-key) yes; none or a wrong one, no",
                  0 if (c1, c2, c3, c4, c5) == (401, 200, 200, 200, 401) else 1,
                  f"none={c1} clave={c2} key={c3} x-api-key={c4} wrong={c5} {''.join(reg)[-800:]}", 0)
        c, l = pedir("/api/claves-api", cab=tok)
        ok = isinstance(l, list) and any(x.get("nombre") == "prueba" and "hash" not in x for x in l) and bool(clave) and clave not in json.dumps(l)
        comprobar("api keys: listed without the key or its hash", 0 if ok else 1, json.dumps(l)[:300], 0)
        c, _ = pedir("/api/claves-api/borrar", {"id": k.get("id", "") if isinstance(k, dict) else ""}, cab=tok)
        c6, _ = pedir("/v1/models", cab={"Authorization": "Bearer " + clave})
        comprobar("api keys: a revoked key no longer works", c6, "", 401)
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=30)
        except Exception:  # noqa: BLE001
            proc.kill()


def probar_movil(env, ia_clave):
    """📱 El móvil por la Wi-Fi: vincular con el código (y nada sin vincular), la API del panel por el móvil (estado y
    chat en directo), la consola, las apps, la biblioteca (subir, listar, ver a trozos con Range, borrar, nada fuera de
    ella) y quitar el móvil desde el panel del PC."""
    import socket, threading, urllib.error, urllib.request
    puertos = []
    for _ in range(2):
        with socket.socket() as so:
            so.bind(("127.0.0.1", 0))
            puertos.append(so.getsockname()[1])
    pc, mv = f"http://127.0.0.1:{puertos[0]}", f"http://127.0.0.1:{puertos[1]}"
    # 📲 (la web de donde el ordenador baja la app de Android, con una versión y luego otra)
    import hashlib, http.server
    web_app = {}
    def publicar(version, bien=True):
        apk = b"PK\x03\x04" + version.encode() * 4000
        web_app["/cece.apk"] = apk
        web_app["/cece-apk.json"] = json.dumps({"version": version, "bytes": len(apk), "sha256": hashlib.sha256(apk if bien else b"otra").hexdigest()}).encode()
        return apk
    class WebApp(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def do_GET(self):
            b = web_app.get(self.path)
            self.send_response(200 if b else 404); self.send_header("Content-Length", str(len(b or b""))); self.end_headers(); self.wfile.write(b or b"")
    web_a = http.server.ThreadingHTTPServer(("127.0.0.1", 0), WebApp)
    threading.Thread(target=web_a.serve_forever, daemon=True).start()
    # (las máquinas de GitHub con Windows corren como administrador: ahí el móvil no controla el PC salvo que se diga)
    env = dict(env, OPENAI_API_KEY=ia_clave, CECE_MOVIL_ADMIN="1", CECE_PRUEBA_SIN_ESPERA="1", CECE_APK_URL=f"http://127.0.0.1:{web_a.server_address[1]}")
    proc = subprocess.Popen([PROGRAMA, "servir", "--puerto", str(puertos[0]), "--movil-puerto", str(puertos[1]), "--sin-revisar", "--sin-color"],
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
    registro = []
    threading.Thread(target=lambda: registro.extend(l.decode("utf-8", "replace") for l in proc.stdout), daemon=True).start()

    def pedir(url, cuerpo=None, cab=None, metodo=None, crudo=False, tipo="application/json"):
        datos = json.dumps(cuerpo).encode() if isinstance(cuerpo, (dict, list)) else cuerpo
        h = {"Content-Type": tipo}
        h.update(cab or {})
        q = urllib.request.Request(url, data=datos, headers=h, method=metodo or ("POST" if datos is not None else "GET"))
        try:
            with urllib.request.urlopen(q, timeout=120) as r:
                b = r.read()
                if crudo:
                    return r.status, b, dict(r.headers)
                t = b.decode("utf-8", "replace")
                return r.status, (json.loads(t) if t.strip().startswith(("{", "[")) else t), dict(r.headers)
        except urllib.error.HTTPError as e:
            return e.code, e.read().decode("utf-8", "replace"), dict(e.headers)
        except Exception as e:  # noqa: BLE001
            return 0, str(e), {}

    try:
        listo = False
        for _ in range(240):
            if proc.poll() is not None:
                break
            if pedir(pc + "/health")[0] == 200:
                listo = True
                break
            time.sleep(0.5)
        comprobar("móvil: servir arranca con el móvil", 0 if listo else 1, "".join(registro), 0, ["Phone", f":{puertos[1]}/movil"])
        if not listo:
            return
        c, html, _ = pedir(pc + "/")
        m = re.search(r'const TOKEN = "([^"]+)"', html if isinstance(html, str) else "")
        tok = {"X-Cece-Token": m.group(1) if m else ""}
        c, est, _ = pedir(pc + "/api/movil", cab=tok)
        ok = c == 200 and isinstance(est, dict) and est.get("activo") and len(est.get("codigo", "")) == 6 and "<svg" in est.get("qr", "")
        comprobar("móvil: el panel del PC enseña la dirección, el código y el QR", 0 if ok else 1, json.dumps(est)[:600], 0)
        if not ok:
            return
        codigo = est["codigo"]
        c, t, _ = pedir(mv + "/movil")
        comprobar("móvil: la página del móvil", c, str(t), 200, ["Connect to your computer", "Files", "Console", 'class="movil"', "What are we cooking", "reproducir(", "X-Cece-Vez"], ["__CECE_TOKEN__", "/*CECE:", "<!--CECE-"])
        c1, _, _ = pedir(mv + "/api/movil/yo")
        c2, _, _ = pedir(mv + "/api/estado")
        malo = "%06d" % ((int(codigo) + 1) % 1000000)
        c3, t3, _ = pedir(mv + "/movil/vincular", {"codigo": malo, "nombre": "prueba"})
        comprobar("móvil: sin vincular no deja nada; con un código malo, tampoco", 0 if (c1, c2, c3) == (401, 401, 403) else 1,
                  f"yo={c1} estado={c2} malo={c3} {t3}", 0)
        c, j, h = pedir(mv + "/movil/vincular", {"codigo": codigo, "nombre": "Móvil de prueba"})
        galleta = re.search(r"cece_movil=([A-Za-z0-9]+)", h.get("Set-Cookie", "") or "")
        comprobar("móvil: vincular con el código", c, json.dumps(j) + " " + str(h.get("Set-Cookie")), 200, ['"ok": true'])
        if not galleta:
            return
        yo = {"Cookie": "cece_movil=" + galleta.group(1)}
        c4, t4, _ = pedir(mv + "/movil/vincular", {"codigo": codigo, "nombre": "otro"})
        comprobar("móvil: el código sirve una sola vez", c4, str(t4), 403)
        c, j, _ = pedir(mv + "/api/movil/yo", cab=yo)
        comprobar("móvil: vinculado", c, json.dumps(j, ensure_ascii=False), 200, ['"movil": "Móvil de prueba"', '"equipo"'])
        c, j, _ = pedir(mv + "/api/estado", cab=yo)
        comprobar("móvil: la API del panel por el móvil (estado)", c, json.dumps(j), 200, ['"version"'])
        c, t, _ = pedir(mv + "/api/chat", {"mensaje": "hola desde el móvil", "modelo": "openai:gpt-5.5", "nivel": "no"}, cab=yo, crudo=True)
        t = t.decode("utf-8", "replace") if isinstance(t, bytes) else str(t)
        comprobar("móvil: chatear (en directo, por el móvil)", c, t[-800:], 200, ['"tipo":"texto"', "eco:", '"tipo":"fin"'])
        c, j, _ = pedir(mv + "/api/movil/consola", {"orden": "echo hola-movil-42"}, cab=yo)
        comprobar("móvil: la consola (PowerShell 5.1 en Windows, bash en Linux y macOS)", c, json.dumps(j), 200, ["hola-movil-42"])
        if WIN:
            c, j, _ = pedir(mv + "/api/movil/consola", {"orden": "echo hola-cmd-42", "shell": "cmd"}, cab=yo)
            comprobar("móvil: la consola en cmd", c, json.dumps(j), 200, ["hola-cmd-42"])
        c, j, _ = pedir(mv + "/api/movil/consola", {"orden": "cd .."}, cab=yo)
        c2, j2, _ = pedir(mv + "/api/movil/consola", {"orden": "cd"}, cab=yo)
        comprobar("móvil: «cd» cambia la carpeta de la consola", 0 if c == 200 and isinstance(j, dict) and isinstance(j2, dict) and
                  j.get("carpeta") == j2.get("salida") else 1, json.dumps([j, j2]), 0)
        c, j, _ = pedir(mv + "/api/movil/apps", cab=yo)
        c2, t2, _ = pedir(mv + "/api/movil/abrir", {"abrir": "rm -rf /no-es-una-app"}, cab=yo)
        comprobar("móvil: lista de apps del PC (y solo abre las de la lista o webs)", 0 if c == 200 and isinstance(j, list) and c2 == 404 else 1,
                  f"apps={c} ({len(j) if isinstance(j, list) else j}) abrir_rara={c2} {t2}", 0)
        c, j, _ = pedir(mv + "/api/movil/biblioteca", cab=yo)
        nombres = [x.get("nombre") for x in j.get("cosas", [])] if isinstance(j, dict) else []
        comprobar("móvil: la biblioteca con sus carpetas", 0 if c == 200 and all(n in nombres for n in ("peliculas", "series", "musica", "videos", "fotos")) else 1,
                  json.dumps(j)[:400], 0)
        contenido = bytes(range(256)) * 40
        lim = "----cece" + str(os.getpid())
        cuerpo = (f"--{lim}\r\nContent-Disposition: form-data; name=\"archivo\"; filename=\"prueba móvil.mp4\"\r\nContent-Type: video/mp4\r\n\r\n").encode() + \
            contenido + f"\r\n--{lim}--\r\n".encode()
        c, j, _ = pedir(mv + "/api/movil/biblioteca/subir?ruta=videos", cuerpo, cab=yo, tipo="multipart/form-data; boundary=" + lim)
        comprobar("móvil: subir un vídeo a la biblioteca", c, json.dumps(j, ensure_ascii=False) if not isinstance(j, str) else j, 200, ["prueba móvil.mp4"])
        ruta_v = urllib.parse.quote("videos/prueba móvil.mp4")
        c, b, h = pedir(mv + "/movil/archivo?ruta=" + ruta_v, cab=dict(yo, Range="bytes=2-9"), crudo=True)
        comprobar("móvil: ver el vídeo a trozos (Range: se puede saltar)", 0 if c == 206 and b == contenido[2:10] else 1, f"{c} {b[:20]!r} {h.get('Content-Range')}", 0)
        # 🎬 Como Jellyfin: subtítulos .srt → WebVTT (y corridos al saltar), y un MKV convertido al vuelo con ffmpeg.
        srt = "1\r\n00:00:01,000 --> 00:00:02,500\r\nHola desde los subtítulos\r\n\r\n2\r\n00:00:03,000 --> 00:00:04,000\r\nAdiós\r\n"
        cuerpo = (f"--{lim}\r\nContent-Disposition: form-data; name=\"archivo\"; filename=\"capitulo.es.srt\"\r\n\r\n").encode() + srt.encode() + \
            f"\r\n--{lim}--\r\n".encode()
        pedir(mv + "/api/movil/biblioteca/subir?ruta=series", cuerpo, cab=yo, tipo="multipart/form-data; boundary=" + lim)
        # 🎬 Un vídeo en el chat del móvil: sube por aquí, en trozos, y el PC saca lo que ve el modelo.  Sin vincular, no.
        if shutil.which("ffmpeg"):
            gif = pathlib.Path(tempfile.mkdtemp()) / "clip.mp4"
            subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i", "testsrc=size=320x240:rate=10:duration=2", "-c:v", "mpeg4", str(gif)], check=True, timeout=60)
            d, sube = gif.read_bytes(), "/api/adjuntos/subir?nombre=clip.mp4&desde={}&total={}&id={}"
            sin = pedir(mv + sube.format(0, len(d), ""), d, tipo="application/octet-stream")[0]
            c1, j1, _ = pedir(mv + sube.format(0, len(d), ""), d[:5000], cab=yo, tipo="application/octet-stream")
            c, j, _ = pedir(mv + sube.format(5000, len(d), j1["id"] if isinstance(j1, dict) else ""), d[5000:], cab=yo, tipo="application/octet-stream")
            foto = pedir(mv + "/api/captura/" + j["imagenes"][0], cab=yo, crudo=True)[1][:3] if isinstance(j, dict) and j.get("imagenes") else b""
            comprobar("móvil: un vídeo para el chat, en trozos", c, f"sin vincular {sin} · {c1} · {j} · {foto!r}", 200, ["sin vincular 401 · 200", "clip.mp4 (0:02.0, 4 frames)", "xff"])
        c, t, _ = pedir(mv + "/movil/subtitulos?ruta=" + urllib.parse.quote("series/capitulo.es.srt"), cab=yo)
        c2, t2, _ = pedir(mv + "/movil/subtitulos?ruta=" + urllib.parse.quote("series/capitulo.es.srt") + "&t=2", cab=yo)
        comprobar("móvil: subtítulos .srt a WebVTT (y corridos al saltar en el vídeo)", 0 if c == 200 and str(t).startswith("WEBVTT") and
                  "00:00:01.000 --> 00:00:02.500" in str(t) and "Hola desde" in str(t) and "00:00:00.000 --> 00:00:00.500" in str(t2) and
                  "00:00:01.000 --> 00:00:02.000\nAdiós" in str(t2) else 1, f"{t!r}\n{t2!r}", 0)
        mkv = pathlib.Path(tempfile.mkdtemp()) / "capitulo.mkv"
        hecho = shutil.which("ffmpeg") and subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i", "testsrc=size=320x240:rate=25:duration=2",
                                                        "-f", "lavfi", "-i", "sine=frequency=440:duration=2", "-c:v", "mpeg4", "-c:a", "libvorbis", str(mkv)],
                                                       capture_output=True).returncode == 0 and mkv.is_file()
        if not hecho:
            comprobar("móvil: ver un MKV convertido al vuelo (Jellyfin)", 1, "sin ffmpeg en este equipo", 0, opcional=True)
        else:
            cuerpo = (f"--{lim}\r\nContent-Disposition: form-data; name=\"archivo\"; filename=\"capitulo.mkv\"\r\n\r\n").encode() + mkv.read_bytes() + \
                f"\r\n--{lim}--\r\n".encode()
            pedir(mv + "/api/movil/biblioteca/subir?ruta=series", cuerpo, cab=yo, tipo="multipart/form-data; boundary=" + lim)
            c, j, _ = pedir(mv + "/api/movil/info?ruta=" + urllib.parse.quote("series/capitulo.mkv"), cab=yo)
            ok = c == 200 and isinstance(j, dict) and j.get("directo") is False and abs(float(j.get("duracion", 0)) - 2) < 0.5 and \
                any(x.get("ruta") == "series/capitulo.es.srt" for x in j.get("subtitulos", []))
            comprobar("móvil: info del vídeo (dura, no va directo, sus subtítulos de al lado)", 0 if ok else 1, json.dumps(j, ensure_ascii=False), 0)
            c, b, h = pedir(mv + "/movil/ver?ruta=" + urllib.parse.quote("series/capitulo.mkv") + "&t=0.5", cab=yo, crudo=True)
            ok = c == 200 and isinstance(b, bytes) and len(b) > 2000 and b[4:8] == b"ftyp"
            comprobar("móvil: ver un MKV convertido al vuelo (MP4 por trozos, Jellyfin)", 0 if ok else 1,
                      f"{c} {len(b) if isinstance(b, bytes) else b} {b[:12] if isinstance(b, bytes) else ''!r} codificador={j.get('codificador') if isinstance(j, dict) else ''}", 0)
        malos = [pedir(mv + "/movil/archivo?ruta=" + urllib.parse.quote(r), cab=yo)[0] for r in ("../movil/dispositivos.json", "/etc/passwd", "videos/../../claves.json")]
        comprobar("móvil: nada fuera de la biblioteca", 0 if all(x == 404 for x in malos) else 1, str(malos), 0)
        # 🖥 Los archivos del ordenador, que no son de la biblioteca: se ven y se descargan; los datos de Cece, no; y borrar, tampoco.
        fuera = pathlib.Path(tempfile.mkdtemp(prefix="cece-pc-")).resolve()
        (fuera / "Vídeos").mkdir()
        (fuera / "Vídeos" / "peli.mp4").write_bytes(contenido * 40)
        (fuera / "pagina.html").write_text("<script>alert(1)</script>")
        (fuera / "viejo.srt").write_bytes("1\n00:00:01,000 --> 00:00:02,000\nMañana\n".encode("latin-1"))
        de = lambda p: urllib.parse.quote("pc:" + pathlib.Path(p).as_posix())
        c, j, _ = pedir(mv + "/api/movil/biblioteca?ruta=" + de(fuera), cab=yo)
        c2, b, h = pedir(mv + "/movil/archivo?ruta=" + de(fuera / "Vídeos" / "peli.mp4"), cab=dict(yo, Range="bytes=256-263"), crudo=True)
        c3, _, h3 = pedir(mv + "/movil/archivo?ruta=" + de(fuera / "pagina.html"), cab=yo, crudo=True)
        c4, t4, _ = pedir(mv + "/movil/subtitulos?ruta=" + de(fuera / "viejo.srt"), cab=yo)
        c5, j5, _ = pedir(mv + "/api/movil/biblioteca/borrar", {"ruta": "pc:" + (fuera / "pagina.html").as_posix()}, cab=yo)
        datos_cece = pathlib.Path(env["CECE_HOME"])
        prohibido = [pedir(mv + "/movil/archivo?ruta=" + r, cab=yo)[0] for r in (de(datos_cece / "UserAndChats" / "movil" / "dispositivos.json"), de(datos_cece / "config.json"),
                     de(fuera) + "/../" + urllib.parse.quote(fuera.name) + "/pagina.html", urllib.parse.quote("pc:pagina.html"))]
        sin = [pedir(mv + r)[0] for r in ("/movil/archivo?ruta=" + de(fuera / "pagina.html"), "/api/movil/sitios", "/api/movil/videos")]
        comprobar("móvil: los archivos del ordenador (y ni los datos de Cece, ni borrar, ni sin vincular)", 0,
                  f"{c} {json.dumps(j, ensure_ascii=False)}\nvídeo {c2} {b == contenido[:8]} · página {c3} {h3.get('Content-Disposition')} · {t4!r}\nborrar {c5} {(fuera / 'pagina.html').exists()} · prohibido {prohibido} · sin vincular {sin}", 0,
                  ['"Vídeos"', '"pagina.html"', "vídeo 206 True", "página 200 attachment", "Mañana", "borrar 403 True", "prohibido [404, 404, 404, 404]", "sin vincular [401, 401, 401]"])
        shutil.rmtree(fuera, ignore_errors=True)
        # 🎬 Todos los vídeos, y por dónde ibas.
        if hecho:
            c, _, _ = pedir(mv + "/api/movil/posicion", {"ruta": "series/capitulo.mkv", "t": 1.25, "dura": 2}, cab=yo)
            (datos_cece / "UserAndChats" / "biblioteca" / "series" / "Mi serie S01E02.mkv").write_bytes(mkv.read_bytes() + b"\0" * 400000)
            c1, j1, _ = pedir(mv + "/api/movil/videos?de_nuevo=1", cab=yo)
            c2, _, _ = pedir(mv + "/api/movil/posicion", {"ruta": "series/Mi serie S01E02.mkv", "t": 1.25, "dura": 2}, cab=yo)
            v = [x for x in pedir(mv + "/api/movil/videos", cab=yo)[1]["videos"] if x["sitio"] == "Library"]
            c3, b3, _ = pedir(mv + "/movil/miniatura?ruta=" + urllib.parse.quote("series/capitulo.mkv"), cab=yo, crudo=True)
            comprobar("móvil: los vídeos con su miniatura y por dónde ibas", 0, f"{c} {c1} {c2} {json.dumps(v, ensure_ascii=False)} mini {c3} {b3[:3] if isinstance(b3, bytes) else b3!r}", 0,
                      ["200 200 200", "Mi serie S01E02", '"t": 1.25', "mini 200 b'\\xff\\xd8\\xff'"])
        # 📲 La app se instala desde la web del ordenador, que la baja (y comprueba) solo; sin vincular, porque es solo la app.
        c, t, _ = pedir(mv + "/app")
        apk = publicar("6.9.2")
        c1, j1, _ = pedir(mv + "/movil/app.json")
        pasos = [j1.get("version")]
        for v, bien in (("6.10.0", False), ("6.10.0", True), ("6.9.9", True)):  # (dañada: se queda la que hay; nueva; más vieja)
            a = publicar(v, bien)
            pasos.append(pedir(mv + "/movil/app.json")[1].get("version"))
            apk = a if v == "6.10.0" and bien else apk
        c2, b2, h2 = pedir(mv + "/movil/cece.apk", crudo=True)
        c3, j3, _ = pedir(mv + "/api/movil/yo", cab=yo)
        c4, j4, _ = pedir(pc + "/api/movil", cab=tok)
        comprobar("móvil: la app se instala desde la web del ordenador", 0,
                  f"{c} {t}\n{c1} {json.dumps(j1)}\npasos {pasos} {sorted(x.name for x in (datos_cece / 'app-android').iterdir())}\napk {c2} {b2 == apk} {h2.get('Content-Type')} {h2.get('Content-Disposition')}\nyo {j3.get('app')} · panel {j4['app']['url']} {j4['app']['version']} {j4['app']['qr'][:4]}", 0,
                  ["200 <!doctype html>", "Cece for Android", "Add to Home Screen", "http://", '200 {"bytes": 20004, "hay": true, "version": "6.9.2"}',
                   'apk 200 True application/vnd.android.package-archive attachment; filename="cece.apk"', "pasos ['6.9.2', '6.9.2', '6.10.0', '6.10.0'] ['cece-6.10.0.apk', 'cece-apk.json']", "yo 6.10.0 · panel http://", "/app 6.10.0 <svg"], ["<!--CECE-"])
        # 📡 Si la conexión se corta y se repite, no se hace dos veces; y el ordenador prueba que es el suyo sin enseñar la llave.
        marca = pathlib.Path(tempfile.mkdtemp()) / "veces.txt"
        orden_vez = {"orden": f"echo uno >> {marca.as_posix()}" if not WIN else f"Add-Content -Path '{marca}' -Value uno"}
        dos = [pedir(mv + "/api/movil/consola", orden_vez, cab=dict(yo, **{"X-Cece-Vez": "prueba-1"})) for _ in range(2)]
        reto = "a1b2c3d4e5f60718"
        c, j, _ = pedir(mv + "/movil/hola?reto=" + reto)
        import hashlib
        prueba = hashlib.sha256(f"cece-movil|{reto}|{galleta.group(1)}".encode()).hexdigest()
        c2, j2, _ = pedir(pc + "/health")
        comprobar("móvil: repetir no hace dos veces, y se reconoce al ordenador vinculado sin enseñar la llave", 0,
                  f"{dos[0][0]} {dos[1][0]} {dos[1][1]} veces {len(marca.read_text().split()) if marca.exists() else 0} · hola {c} {prueba in j.get('pruebas', [])} {galleta.group(1) in json.dumps(j)} · vida {j.get('vida') == j2.get('vida') != None}", 0,
                  ["200 409", "already received", "veces 1", "hola 200 True False", "vida True"])
        # 🖥 El panel usa lo mismo, con su galleta; sin ella, nada.
        gm = re.search(r"cece_medios=([A-Za-z0-9]+)", str(pedir(pc + "/", crudo=True)[2].get("Set-Cookie")))
        con = [pedir(pc + "/movil/archivo?ruta=" + urllib.parse.quote("series/capitulo.es.srt"), cab=x, crudo=True)[0] for x in ({}, {"Cookie": "cece_medios=mala"}, {"Cookie": "cece_medios=" + (gm.group(1) if gm else "")})]
        comprobar("panel: los vídeos y los archivos, solo desde el panel", 0, f"{con} {pedir(pc + '/api/movil/sitios')[0]} {pedir(pc + '/api/movil/sitios', cab=tok)[0]}", 0, ["[403, 403, 200] 403 200"])
        c, j, _ = pedir(mv + "/api/movil/biblioteca/borrar", {"ruta": "videos/prueba móvil.mp4"}, cab=yo)
        c2, j2, _ = pedir(mv + "/api/movil/biblioteca?ruta=videos", cab=yo)
        comprobar("móvil: borrar (a la papelera de la biblioteca)", 0 if c == 200 and "prueba" not in json.dumps(j2) else 1, json.dumps([j, j2])[:400], 0)
        c, t, _ = pedir(mv + "/api/movil/consola", b"orden=ls", cab=yo, tipo="text/plain")
        comprobar("móvil: un POST sin JSON (de otra web) no vale", c, str(t), 415)
        disp = pedir(pc + "/api/movil", cab=tok)[1].get("dispositivos", [])
        if disp:
            pedir(pc + "/api/movil/quitar", {"id": disp[0]["id"]}, cab=tok)
        c, _, _ = pedir(mv + "/api/movil/yo", cab=yo)
        comprobar("móvil: quitado desde el panel del PC, ya no entra", 0 if disp and c == 401 else 1, f"{len(disp)} vinculados · yo={c}", 0)
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=30)
        except subprocess.TimeoutExpired:
            proc.kill()


def probar_movil_admin(env):
    """🛡 En Windows, con Cece abierto como administrador, el móvil no controla el PC: ni consola, ni apps, ni agentes."""
    import ctypes, socket, threading, urllib.error, urllib.request
    if not ctypes.windll.shell32.IsUserAnAdmin():
        return
    puertos = []
    for _ in range(2):
        with socket.socket() as so:
            so.bind(("127.0.0.1", 0))
            puertos.append(so.getsockname()[1])
    pc, mv = f"http://127.0.0.1:{puertos[0]}", f"http://127.0.0.1:{puertos[1]}"
    env = {k: v for k, v in env.items() if k != "CECE_MOVIL_ADMIN"}
    proc = subprocess.Popen([PROGRAMA, "servir", "--puerto", str(puertos[0]), "--movil-puerto", str(puertos[1]), "--sin-revisar", "--sin-color"],
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
    registro = []
    threading.Thread(target=lambda: registro.extend(l.decode("utf-8", "replace") for l in proc.stdout), daemon=True).start()

    def pedir(url, cuerpo=None, cab=None):
        q = urllib.request.Request(url, data=json.dumps(cuerpo).encode() if cuerpo is not None else None,
                                   headers={"Content-Type": "application/json", **(cab or {})})
        try:
            with urllib.request.urlopen(q, timeout=60) as r:
                return r.status, r.read().decode("utf-8", "replace"), r.headers
        except urllib.error.HTTPError as e:
            return e.code, e.read().decode("utf-8", "replace"), e.headers
        except Exception as e:  # noqa: BLE001
            return 0, str(e), {}

    try:
        for _ in range(240):
            if proc.poll() is not None or pedir(pc + "/health")[0] == 200:
                break
            time.sleep(0.5)
        m = re.search(r'const TOKEN = "([^"]+)"', pedir(pc + "/")[1])
        est = json.loads(pedir(pc + "/api/movil", cab={"X-Cece-Token": m.group(1) if m else ""})[1] or "{}")
        g = re.search(r"cece_movil=([A-Za-z0-9]+)", str(pedir(mv + "/movil/vincular", {"codigo": est.get("codigo", ""), "nombre": "admin"})[2].get("Set-Cookie")))
        yo = {"Cookie": "cece_movil=" + (g.group(1) if g else "")}
        r = {"biblioteca": pedir(mv + "/api/movil/biblioteca", cab=yo)[0],
             "consola": pedir(mv + "/api/movil/consola", {"orden": "echo no"}, yo)[0],
             "abrir": pedir(mv + "/api/movil/abrir", {"abrir": "https://example.com"}, yo)[0],
             "agente": pedir(mv + "/api/chat", {"mensaje": "hola", "agente": "operador"}, yo)[0],
             "permiso": pedir(mv + "/api/permiso", {"id": "x", "si": True}, yo)[0]}
        ok = r["biblioteca"] == 200 and all(r[k] == 403 for k in ("consola", "abrir", "agente", "permiso"))
        comprobar("móvil: con Cece como administrador, sin consola, apps ni agentes", 0 if ok else 1, json.dumps(r) + "\n" + "".join(registro)[-800:],
                  0, ["Cece runs as administrator"])
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=30)
        except subprocess.TimeoutExpired:
            proc.kill()


def probar_carga(modelo, env):
    """🏋 Carga: muchos clientes en streaming a la vez (algunos se van a medias, uno durante la lectura del prompt),
    sobrecarga con 503 + Retry-After, /health y /metrics, y parada ordenada con Ctrl+C."""
    import http.client, signal as sig, socket, threading
    with socket.socket() as so:
        so.bind(("127.0.0.1", 0))
        puerto = so.getsockname()[1]
    windows = os.name == "nt"  # (allí Ctrl+C llega como CTRL_BREAK a un grupo de procesos propio)
    proc = subprocess.Popen([PROGRAMA, "servir", modelo, "--puerto", str(puerto), "--sin-revisar", "--motor", "cece", "--sin-color",
                             "--paralelo", "3", "--cola", "6"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env,
                            creationflags=subprocess.CREATE_NEW_PROCESS_GROUP if windows else 0)
    registro = []
    threading.Thread(target=lambda: registro.extend(l.decode("utf-8", "replace") for l in proc.stdout), daemon=True).start()

    def get(ruta):
        try:
            c = http.client.HTTPConnection("127.0.0.1", puerto, timeout=10)
            c.request("GET", ruta)
            r = c.getresponse()
            return r.status, r.read().decode("utf-8", "replace")
        except Exception as e:  # noqa: BLE001
            return 0, str(e)

    def cliente(i, res, cortar_tras=None, prompt="hola"):
        t0 = time.time()
        try:
            c = http.client.HTTPConnection("127.0.0.1", puerto, timeout=600)
            cuerpo = json.dumps({"model": modelo, "stream": True, "max_tokens": 24, "reasoning_effort": "none",
                                 "messages": [{"role": "user", "content": prompt}]})
            c.request("POST", "/v1/chat/completions", cuerpo, {"Content-Type": "application/json"})
            r = c.getresponse()
            if r.status != 200:
                res[i] = {"codigo": r.status, "retry": r.getheader("Retry-After")}
                r.read()
                return
            primero, trozos, fin = None, 0, False
            while True:
                linea = r.fp.readline()
                if not linea:
                    break
                if linea.startswith(b"data: [DONE]"):
                    fin = True
                    break
                if linea.startswith(b"data: ") and b'"content"' in linea:
                    trozos += 1
                    primero = primero or time.time() - t0
                    if cortar_tras is not None and trozos >= cortar_tras:
                        c.sock.close()  # 🔌 el cliente se va a medias
                        break
            res[i] = {"codigo": 200, "primero": primero, "trozos": trozos, "fin": fin, "t": time.time() - t0}
        except Exception as e:  # noqa: BLE001
            res[i] = {"codigo": 0, "error": str(e)}

    try:
        listo = False
        for _ in range(240):
            if proc.poll() is not None:
                break
            if get("/health")[0] == 200:
                listo = True
                break
            time.sleep(0.5)
        comprobar("carga: arranca", 0 if listo else 1, "".join(registro), 0, ["serving"])
        if not listo:
            return
        # Calentar (carga el modelo) antes de medir.
        res = {}
        cliente(0, res)
        # 1) 12 clientes a la vez con cola 6: unos 6 entran (3 escribiendo + 3 esperando), el resto recibe 503.
        res = {}
        largo = "cuéntame una historia " * 60
        hilos = [threading.Thread(target=cliente, args=(i, res, 2 if i % 4 == 1 else None, largo if i == 2 else "hola")) for i in range(12)]
        t0 = time.time()
        for h in hilos:
            h.start()
        for h in hilos:
            h.join(900)
        t_total = time.time() - t0
        ok = [r for r in res.values() if r["codigo"] == 200]
        rech = [r for r in res.values() if r["codigo"] == 503]
        otros = [r for r in res.values() if r["codigo"] not in (200, 503)]
        completos = [r for r in ok if r["fin"]]
        ttft = sorted(r["primero"] for r in ok if r.get("primero"))
        trozos = sum(r["trozos"] for r in ok)
        resumen = (f"{len(ok)} servidas ({len(completos)} enteras) · {len(rech)} «ocupado» · {len(otros)} otras · "
                   f"{trozos} trozos en {t_total:.1f} s = {trozos / max(t_total, 1e-9):.1f} trozos/s · "
                   f"primer token: mediana {ttft[len(ttft) // 2] if ttft else 0:.2f} s, peor {ttft[-1] if ttft else 0:.2f} s\n"
                   + json.dumps(res, indent=None, default=str))
        bien = not otros and ok and rech and all(r["retry"] for r in rech) and len(completos) >= 2
        comprobar("carga: 12 a la vez con cola 6 (503 + Retry-After, cortes a medias)", 0 if bien else 1, resumen, 0)
        # 2) Tras los cortes no queda nada colgado y el servidor sigue sano.
        en_marcha = None
        for _ in range(60):
            c, t = get("/health")
            try:
                en_marcha = json.loads(t).get("en_marcha")
            except Exception:  # noqa: BLE001
                en_marcha = None
            if en_marcha == 0:
                break
            time.sleep(0.5)
        comprobar("carga: no queda nada colgado", 0 if en_marcha == 0 else 1, t, 0, ['"status":"ok"'])
        res = {}
        cliente(0, res)
        comprobar("carga: sigue respondiendo", 0 if res[0].get("fin") else 1, json.dumps(res), 0)
        c, t = get("/metrics")
        comprobar("carga: /metrics (Prometheus)", c, t, 200, ["# TYPE cece_peticiones_total counter", "cece_rechazadas_total",
                                                               "cece_modelo_tokens_escritos_total{modelo=", "cece_lote_huecos{"],
                  ["cece_rechazadas_total 0\n"])
        # 3) Parada ordenada: con una petición en marcha, Ctrl+C corta y sale bien.
        res = {}
        h = threading.Thread(target=cliente, args=(0, res, None, "hola"))
        h.start()
        time.sleep(0.3)
        proc.send_signal(sig.CTRL_BREAK_EVENT if windows else sig.SIGINT)
        try:
            rc = proc.wait(60)
        except subprocess.TimeoutExpired:
            rc = -999
        h.join(30)
        time.sleep(0.2)
        # (en Windows el aviso solo llega si hay consola; sin ella no es un fallo del programa)
        comprobar("carga: parada ordenada con Ctrl+C", rc, "".join(registro[-12:]), 0, ["Stopping", "Stopped"], opcional=windows)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()


def probar_servidor(modelo, env, ia_clave):
    """🌐 «servir»: API de OpenAI, Anthropic y Responses (con herramientas, por el servidor falso), panel, seguridad,
    agentes con permiso, documentos, memoria, ajustes y peticiones a la vez (lote continuo)."""
    import socket, threading, urllib.error, urllib.request
    with socket.socket() as so:
        so.bind(("127.0.0.1", 0))
        puerto = so.getsockname()[1]
    base = f"http://127.0.0.1:{puerto}"
    env = dict(env, OPENAI_API_KEY=ia_clave, DEEPSEEK_API_KEY=ia_clave)
    proc = subprocess.Popen([PROGRAMA, "servir", modelo, "--puerto", str(puerto), "--sin-revisar", "--motor", "cece", "--sin-color",
                             "--paralelo", "2"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
    registro = []
    threading.Thread(target=lambda: registro.extend(l.decode("utf-8", "replace") for l in proc.stdout), daemon=True).start()

    def pedir(ruta, cuerpo=None, cab=None, metodo=None, crudo=False, timeout=600):
        datos = json.dumps(cuerpo).encode() if isinstance(cuerpo, (dict, list)) else cuerpo
        h = {"Content-Type": "application/json"}
        h.update(cab or {})
        q = urllib.request.Request(base + ruta, data=datos, headers=h, method=metodo or ("POST" if datos is not None else "GET"))
        try:
            with urllib.request.urlopen(q, timeout=timeout) as r:
                t = r.read().decode("utf-8", "replace")
                return r.status, t if crudo else (json.loads(t) if t.strip().startswith(("{", "[")) else t)
        except urllib.error.HTTPError as e:
            return e.code, e.read().decode("utf-8", "replace")
        except Exception as e:  # noqa: BLE001
            return 0, str(e)

    try:
        listo = False
        for _ in range(240):
            if proc.poll() is not None:
                break
            if pedir("/health", timeout=5)[0] == 200:
                listo = True
                break
            time.sleep(0.5)
        comprobar("servir: arranca", 0 if listo else 1, "".join(registro), 0, ["serving", "/v1"])
        if not listo:
            return
        c, j = pedir("/v1/models")
        comprobar("servir: /v1/models", c, json.dumps(j), 200, ['"auto"', "agente:programador"])
        c, j = pedir("/v1/chat/completions", {"model": "prueba-moe-F16", "max_tokens": 6, "messages": [{"role": "user", "content": "hola"}]})
        comprobar("servir: chat/completions", c, json.dumps(j), 200, ['"chat.completion"', '"completion_tokens"'])
        c, t = pedir("/v1/chat/completions", {"model": "x", "stream": True, "max_tokens": 4, "reasoning_effort": "none",
                                               "messages": [{"role": "user", "content": "hola"}]}, crudo=True)
        comprobar("servir: chat/completions en streaming", c, t, 200, ["chat.completion.chunk", "data: [DONE]"])
        herr = [{"type": "function", "function": {"name": "tiempo", "description": "El tiempo", "parameters": {"type": "object"}}}]
        c, j = pedir("/v1/chat/completions", {"model": "openai:modelo-herramienta", "messages": [{"role": "user", "content": "¿tiempo?"}], "tools": herr})
        comprobar("servir: herramientas (OpenAI)", c, json.dumps(j), 200, ['"tool_calls"', '"name": "tiempo"', '"finish_reason": "tool_calls"'])
        vuelta = [{"role": "user", "content": "¿tiempo?"},
                  {"role": "assistant", "content": None, "tool_calls": [{"id": "c1", "type": "function", "function": {"name": "tiempo", "arguments": "{}"}}]},
                  {"role": "tool", "tool_call_id": "c1", "content": "21 grados"}]
        c, j = pedir("/v1/chat/completions", {"model": "openai:modelo-herramienta", "messages": vuelta, "tools": herr})
        comprobar("servir: resultado de la herramienta vuelve al modelo", c, json.dumps(j, ensure_ascii=False), 200, ["recibido: 21 grados"])
        c, t = pedir("/v1/messages", {"model": "openai:modelo-herramienta", "max_tokens": 100, "stream": True,
                                      "messages": [{"role": "user", "content": "¿tiempo?"}],
                                      "tools": [{"name": "tiempo", "input_schema": {"type": "object"}}]}, cab={"anthropic-version": "2023-06-01"}, crudo=True)
        comprobar("servir: Anthropic /v1/messages con herramientas", c, t, 200, ["message_start", '"tool_use"', "input_json_delta", "message_stop"])
        # 👁 Imágenes por la API (data URL de OpenAI y bloque «image» de Anthropic): llegan al modelo como imagen.
        import base64
        dimg = pathlib.Path(tempfile.mkdtemp(prefix="cece-img-"))
        png_prueba(dimg / "i.png")
        b64 = base64.b64encode((dimg / "i.png").read_bytes()).decode()
        c, j = pedir("/v1/chat/completions", {"model": "openai:gpt-5.5", "messages": [{"role": "user", "content": [
            {"type": "text", "text": "¿qué ves?"}, {"type": "image_url", "image_url": {"url": "data:image/png;base64," + b64}}]}]})
        comprobar("servir: imagen por /v1/chat/completions", c, json.dumps(j, ensure_ascii=False), 200, ["imagenes=1"])
        c, t = pedir("/v1/messages", {"model": "openai:gpt-5.5", "max_tokens": 100, "messages": [{"role": "user", "content": [
            {"type": "image", "source": {"type": "base64", "media_type": "image/png", "data": b64}}, {"type": "text", "text": "¿qué ves?"}]}]},
            cab={"anthropic-version": "2023-06-01"}, crudo=True)
        comprobar("servir: imagen por /v1/messages (Anthropic)", c, t, 200, ["imagenes=1"])
        c, j = pedir("/v1/chat/completions", {"model": "deepseek:deepseek-v4-pro", "messages": [{"role": "user", "content": [
            {"type": "text", "text": "hola"}, {"type": "image_url", "image_url": {"url": "data:image/png;base64," + b64}}]}]})
        comprobar("servir: imagen a un modelo que no ve (una nota, sin error)", c, json.dumps(j, ensure_ascii=False), 200, ["eco: modelo="],
                  ["imagenes="])
        c, j = pedir("/v1/messages/count_tokens", {"model": "x", "messages": [{"role": "user", "content": "hola que tal"}]})
        comprobar("servir: count_tokens", c, json.dumps(j), 200, ["input_tokens"])
        c, t = pedir("/v1/responses", {"model": "openai:modelo-herramienta", "stream": True, "input": "usa shell",
                                       "tools": [{"type": "function", "name": "shell", "parameters": {"type": "object"}}]}, crudo=True)
        comprobar("servir: Responses con herramientas", c, t, 200, ["response.created", '"function_call"', "response.completed"])
        # 🔐 seguridad
        c, t = pedir("/api/estado")
        comprobar("servir: la API del panel pide su token", c, str(t), 403)
        c, t = pedir("/v1/models", cab={"Host": "malo.example.com"})
        comprobar("servir: Host de otra web", c, str(t), 403)
        c, t = pedir("/v1/chat/completions", b'{"messages":[]}', cab={"Content-Type": "text/plain"})
        comprobar("servir: POST que no es JSON", c, str(t), 415)
        c, html = pedir("/", crudo=True)
        m = re.search(r'const TOKEN = "([^"]+)"', html if isinstance(html, str) else "")
        comprobar("servir: panel web", c, html[:300] if isinstance(html, str) else str(html), 200, ["<!doctype html>"])
        tok = {"X-Cece-Token": m.group(1) if m else ""}
        c, j = pedir("/api/estado", cab=tok)
        comprobar("servir: estado del equipo y de los modelos", c, json.dumps(j), 200, ['"equipo"', '"monitor"', '"cargados"', '"lote"'])
        # 🤖 agente con herramienta que pide permiso (se le da desde «el panel»)
        q = urllib.request.Request(base + "/api/chat", data=json.dumps({"mensaje": "usa ejecutar_codigo", "agente": "programador",
                                   "modelo": "openai:modelo-herramienta"}).encode(), headers=dict(tok, **{"Content-Type": "application/json"}))
        eventos = []
        try:
            with urllib.request.urlopen(q, timeout=300) as r:
                for linea in r:
                    linea = linea.decode().strip()
                    if not linea.startswith("data: "):
                        continue
                    ev = json.loads(linea[6:])
                    eventos.append(ev)
                    if ev.get("tipo") == "permiso":
                        pedir("/api/permiso", {"id": ev["id"], "si": True}, cab=tok)
        except Exception as e:  # noqa: BLE001
            eventos.append({"error": str(e)})
        comprobar("servir: agente que ejecuta código con permiso", 0, json.dumps(eventos, ensure_ascii=False), 0,
                  ['"permiso"', "42", '"fin"'])
        # 🤖 operador: controla el equipo sin pedir permiso; solo pregunta (se le contesta desde «el panel»)
        import ia_falsa
        q = urllib.request.Request(base + "/api/chat", data=json.dumps({"mensaje": "haz la tarea", "agente": "operador",
                                   "modelo": "openai:modelo-agente"}).encode(), headers=dict(tok, **{"Content-Type": "application/json"}))
        eventos = []
        try:
            with urllib.request.urlopen(q, timeout=300) as r:
                for linea in r:
                    linea = linea.decode().strip()
                    if not linea.startswith("data: "):
                        continue
                    ev = json.loads(linea[6:])
                    eventos.append(ev)
                    if ev.get("tipo") == "pregunta":
                        pedir("/api/respuesta", {"id": ev["id"], "texto": "azul"}, cab=tok)
        except Exception as e:  # noqa: BLE001
            eventos.append({"error": str(e)})
        f = pathlib.Path(ia_falsa.CARPETA_AGENTE) / "sub" / "agente-prueba.txt"
        todo = json.dumps(eventos, ensure_ascii=False) + "\narchivo: " + (f.read_text(encoding="utf-8") if f.is_file() else "(no está)")
        comprobar("servir: operador controla el equipo sin pedir permiso (terminal, archivos, preguntar)", 0, todo, 0,
                  ["hola-agente-42", "Edited", '"pregunta"', "The user's answer: azul", "terminado", "archivo: adiós mundo"],
                  ['"permiso"'])
        # 🔐 Lo mismo con «permissions ask»: el panel pregunta antes de cada acción (aquí, no a escribir el archivo).
        f.unlink(missing_ok=True)
        pedir("/api/config", {"clave": "permissions", "valor": "ask"}, cab=tok)
        q = urllib.request.Request(base + "/api/chat", data=json.dumps({"mensaje": "haz la tarea", "agente": "operador",
                                   "modelo": "openai:modelo-agente"}).encode(), headers=dict(tok, **{"Content-Type": "application/json"}))
        eventos = []
        try:
            with urllib.request.urlopen(q, timeout=300) as r:
                for linea in r:
                    linea = linea.decode().strip()
                    if not linea.startswith("data: "):
                        continue
                    ev = json.loads(linea[6:])
                    eventos.append(ev)
                    if ev.get("tipo") == "pregunta":
                        pedir("/api/respuesta", {"id": ev["id"], "texto": "azul"}, cab=tok)
                    if ev.get("tipo") == "permiso":
                        pedir("/api/permiso", {"id": ev["id"], "si": ev["nombre"] != "escribir_archivo"}, cab=tok)
        except Exception as e:  # noqa: BLE001
            eventos.append({"error": str(e)})
        pedir("/api/config", {"clave": "permissions", "valor": "free"}, cab=tok)
        pedidos = [ev["nombre"] for ev in eventos if ev.get("tipo") == "permiso"]
        todo = json.dumps(eventos, ensure_ascii=False) + "\npedidos: " + ",".join(pedidos) + "\narchivo: " + ("está" if f.is_file() else "(no está)")
        comprobar("servir: operador con permissions ask pregunta antes de cada acción", 0, todo, 0,
                  ["pedidos: terminal,escribir_archivo,", "didn't allow «escribir_archivo»", "hola-agente-42", "archivo: (no está)", "terminado"],
                  ["pantalla,"])
        # 📚 documentos y 🧠 memoria
        c, j = pedir("/api/documentos", {"nombre": "notas", "texto": "El gato Pepito vive en Albacete y le gustan las sardinas."}, cab=tok)
        c, j = pedir("/api/documentos/buscar?q=Pepito", cab=tok)
        comprobar("servir: documentos (RAG)", c, json.dumps(j, ensure_ascii=False), 200, ["Albacete"])
        pedir("/api/memoria", {"texto": "prefiere respuestas cortas"}, cab=tok)
        c, j = pedir("/api/memoria", cab=tok)
        comprobar("servir: memoria", c, json.dumps(j, ensure_ascii=False), 200, ["respuestas cortas"])
        c, j = pedir("/api/config", {"clave": "servir-paralelo", "valor": "2"}, cab=tok)
        comprobar("servir: ajustes", c, json.dumps(j), 200, ['"ok": true'])
        c, j = pedir("/v1/messages/count_tokens", {"model": None, "stream": None, "messages": [{"role": "user", "content": "hola"}]}, cab=tok)
        comprobar("servir: campos a null como si no estuvieran", c, str(j), 200, ["input_tokens"])
        c, j = pedir("/v1/chat/completions", {"model": "auto", "messages": [{"role": "assistant", "tool_calls": [None]}]}, cab=tok)
        comprobar("servir: un campo con el tipo equivocado es 400, no 500", c, str(j), 400)
        c, j = pedir("/api/config", {"clave": "no-existe", "valor": "1"}, cab=tok)
        comprobar("servir: ajuste que no existe", c, str(j), 400)
        # 🚦 dos peticiones a la vez (lote continuo)
        res = []
        def una(i):
            res.append(pedir("/v1/chat/completions", {"model": "prueba-moe-F16", "max_tokens": 8, "reasoning_effort": "none",
                                                      "messages": [{"role": "user", "content": f"historia {i}"}]}))
        hs = [threading.Thread(target=una, args=(i,)) for i in range(2)]
        [h.start() for h in hs]
        [h.join() for h in hs]
        c, j = pedir("/api/estado", cab=tok)
        lote = next((x.get("lote") for x in (j.get("cargados", []) if isinstance(j, dict) else []) if x.get("lote")), None)
        comprobar("servir: dos peticiones a la vez (lote continuo)", 0 if all(x[0] == 200 for x in res) and lote else 1,
                  json.dumps(res)[:600] + " · " + json.dumps(lote), 0)
        # ⏹ Parar desde el panel (lo usa la app de Windows): sin el token, no; con él, para de forma ordenada.
        c, _ = pedir("/api/apagar", {})
        comprobar("servir: /api/apagar sin el token del panel, no", c, "", 403)
        c, _ = pedir("/api/apagar", {}, cab=tok)
        try:
            rc_ap = proc.wait(timeout=60)
        except subprocess.TimeoutExpired:
            rc_ap = -1
        time.sleep(0.5)
        comprobar("servir: /api/apagar para de forma ordenada", 0 if c == 200 and rc_ap == 0 else 1, f"{c} rc={rc_ap} " + "".join(registro[-6:]),
                  0, ["Stopped"])
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=20)
        except subprocess.TimeoutExpired:
            proc.kill()


def nombres_en(carpeta):
    try:
        return set(os.listdir(carpeta))
    except OSError:
        return set()


def buscar_programa():
    exe = "cece-local-ai-run.exe" if WIN else "cece-local-ai-run"
    if WIN:
        cands = [pathlib.Path(os.environ.get("LOCALAPPDATA", "")) / "cece-local-ai" / "bin" / exe]
    else:
        cands = [pathlib.Path.home() / ".local/share/cece-local-ai/bin" / exe]
    w = shutil.which("cece-local-ai-run")
    if w:
        cands.append(pathlib.Path(w))
    for c in cands:
        if c.is_file():
            return str(c)
    sys.exit("no encuentro cece-local-ai-run instalado (usa --programa)")


def interprete_ps():
    r = []
    for n in (["powershell", "pwsh"] if WIN else ["pwsh"]):
        w = shutil.which(n)
        if w:
            r.append((n, w))
    return r


def bash_windows():
    for b in (os.environ.get("ProgramFiles", r"C:\Program Files"), os.environ.get("ProgramW6432", "")):
        if b and os.path.isfile(os.path.join(b, "Git", "bin", "bash.exe")):
            return os.path.join(b, "Git", "bin", "bash.exe")
    return None


class Servidor:
    """Una página web local para probar los plugins web (sin depender de internet)."""

    def __init__(self):
        self.dir = tempfile.mkdtemp(prefix="cece-web-")
        pathlib.Path(self.dir, "index.html").write_text(
            "<html><head><title>Prueba</title><style>p{}</style><script>var x = 1;</script></head><body>"
            "<h1>Hola ñandú</h1><p>uno dos tres cuatro cinco seis siete ocho nueve diez</p></body></html>", encoding="utf-8")
        h = functools.partial(http.server.SimpleHTTPRequestHandler, directory=self.dir)
        h.log_message = lambda *a: None
        self.srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), h)
        self.url = f"http://127.0.0.1:{self.srv.server_address[1]}/"
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()


def probar_descarga_multi():
    """⚡ Varias conexiones a la vez: el archivo se parte, cada una pide su trozo, y sale entero.  También si se corta, si se mata el programa a medias,
    si se cambia el ajuste, si se corta al juntar los trozos, y con servidores que no saben de trozos."""
    datos = os.urandom(6_000_000)
    cerrojo = threading.Lock()

    class Servidor:
        def __init__(self, modo="bien", velocidad=0):
            yo = self
            self.rangos, self.enviado, self.a_la_vez, self.maximo, self.cortados = [], 0, 0, 0, set()

            class H(http.server.BaseHTTPRequestHandler):
                protocol_version = "HTTP/1.1"
                def log_message(self, *a): pass
                def do_GET(self):
                    m = re.match(r"bytes=(\d+)-(\d+)?", self.headers.get("Range") or "")
                    if modo == "403":
                        self.send_response(403); self.send_header("Content-Length", "0"); self.end_headers(); return
                    entero = not m or modo == "sin" or (modo == "miente" and self.headers["Range"] != "bytes=0-0")
                    desde, hasta = (0, len(datos) - 1) if entero else (int(m.group(1)), min(int(m.group(2) or len(datos) - 1), len(datos) - 1))
                    trozo = datos[desde:hasta + 1]
                    self.send_response(200 if entero else 206)
                    if not entero: self.send_header("Content-Range", f"bytes {desde}-{hasta}/{len(datos)}")
                    self.send_header("Content-Length", str(len(trozo)))
                    self.end_headers()
                    with cerrojo:
                        yo.rangos.append(None if entero else (desde, hasta))
                        yo.a_la_vez += 1
                        yo.maximo = max(yo.maximo, yo.a_la_vez)
                        corta = modo == "corta" and hasta > desde and hasta not in yo.cortados
                        yo.cortados.add(hasta)
                    if corta: trozo = trozo[:len(trozo) // 2]
                    try:
                        for i in range(0, len(trozo), 50_000):
                            self.wfile.write(trozo[i:i + 50_000]); self.wfile.flush()
                            with cerrojo: yo.enviado += len(trozo[i:i + 50_000])
                            if velocidad: time.sleep(50_000 / velocidad)
                        if corta: self.connection.shutdown(socket.SHUT_RDWR); self.close_connection = True
                    except OSError: self.close_connection = True
                    finally:
                        with cerrojo: yo.a_la_vez -= 1
            self.s = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
            self.s.daemon_threads = True
            self.s.handle_error = lambda *a: None
            threading.Thread(target=self.s.serve_forever, daemon=True).start()
        def url(self, n): return f"http://127.0.0.1:{self.s.server_address[1]}/{n}"

    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-multi-"))
    env = dict(ENV, CECE_HOME=str(casa / "casa"), CECE_PRUEBA_SIN_ESPERA="1", CECE_CONEXIONES="4", CECE_MULTI_MIN="1000000", NO_PROXY="127.0.0.1", no_proxy="127.0.0.1")
    orden = lambda n, s: ["__probar-bajar", s.url(n), str(casa / n), str(len(datos))]
    bajar = lambda n, s, **mas: prog(orden(n, s), env=dict(env, **mas), timeout=120)
    igual = lambda n: (casa / n).is_file() and (casa / n).read_bytes() == datos
    restos = lambda: sorted(p.name for p in casa.iterdir() if p.is_file() and p.suffix != ".bin")
    servidores = []
    def nuevo(*a, **k): servidores.append(Servidor(*a, **k)); return servidores[-1]
    try:
        s = nuevo()
        c, t = bajar("a.bin", s)
        comprobar("descarga: en cuatro conexiones a la vez, y sale entera", c, f"{t}\nigual {igual('a.bin')} trozos {len({r[0] for r in s.rangos if r and r[1] > 0})} restos {restos()}", 0,
                  ["4 connections at once", "BAJAR BIEN", "igual True trozos 4 restos []"])
        s = nuevo("corta")
        c, t = bajar("b.bin", s)
        comprobar("descarga: cada conexión se corta una vez, y sigue por donde iba", c, f"{t}\nigual {igual('b.bin')} de más {s.enviado > len(datos) * 1.1} restos {restos()}", 0, ["BAJAR BIEN", "igual True de más False restos []"])
        for modo, que in (("sin", "no sabe de trozos"), ("miente", "dice que sabe de trozos y manda el archivo entero")):
            s = nuevo(modo)
            c, t = bajar(modo + ".bin", s)
            comprobar(f"descarga: un servidor que {que}: de una sola, y entera", c, f"{t}\nigual {igual(modo + '.bin')} restos {restos()}", 0, ["BAJAR BIEN", "igual True restos []"])
        s = nuevo("403")
        c, t = bajar("p.bin", s)
        comprobar("descarga: sin permiso, se dice por qué", c, t, 1, ["BAJAR MAL", "HTTP 403", "accept its license"])
        # 💥 Se mata el programa a medias (y sus curl): lo bajado se aprovecha, aunque se haya cambiado el número de conexiones.
        s = nuevo(velocidad=400_000)
        con = {"start_new_session": True} if os.name != "nt" else {}
        p = subprocess.Popen([PROGRAMA, *orden("m.bin", s)], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, **con)
        fin = time.time() + 60
        while s.enviado < 2_500_000 and time.time() < fin: time.sleep(0.05)
        if os.name == "nt": subprocess.run(["taskkill", "/T", "/F", "/PID", str(p.pid)], capture_output=True)
        else: os.killpg(p.pid, signal.SIGKILL)
        p.wait()
        time.sleep(0.5)
        habia = sum(f.stat().st_size for f in casa.glob("m.bin.part.c*") if f.suffix != ".h")
        s2 = nuevo()
        c, t = bajar("m.bin", s2, CECE_CONEXIONES="2")
        comprobar("descarga: se mata a medias y la siguiente vez sigue por donde iba", c, f"{t}\nigual {igual('m.bin')} había {habia > 1_500_000} menos {s2.enviado < len(datos) - 1_000_000} restos {restos()}\n{habia} {s2.enviado}", 0,
                  ["4 connections at once (it goes on where it was)", "BAJAR BIEN", "igual True había True menos True restos []"])
        # Se cortó al juntar los trozos: se acaba de juntar, sin volver a bajar nada.
        t4 = len(datos) // 4
        (casa / "j.bin.part").write_bytes(datos[:t4 + 1234])
        for i in (1, 2, 3): (casa / f"j.bin.part.c{i}of4-{len(datos)}").write_bytes(datos[i * t4:(i + 1) * t4])
        (casa / "j.bin.part.c0of3-999").write_bytes(b"de otro archivo")
        s = nuevo()
        c, t = bajar("j.bin", s)
        comprobar("descarga: cortada al juntar los trozos, se acaba sin bajar nada otra vez", c, f"{t}\nigual {igual('j.bin')} pedido {s.rangos} restos {restos()}", 0, ["BAJAR BIEN", "igual True pedido [(0, 0)] restos []"])
        # El ajuste.
        c1, t1 = prog(["settings", "connections", "3"], env=env)
        s = nuevo()
        c2, t2 = bajar("e.bin", s, CECE_CONEXIONES="")
        c3, t3 = prog(["settings", "connections", "40"], env=env)
        comprobar("descarga: «cece settings connections 3»", c1 or c2, t1 + t2 + t3 + f"\nigual {igual('e.bin')}", 0, ["3 connections at once", "igual True", "from 1 to 16"])
    finally:
        for s in servidores: s.s.shutdown()
        shutil.rmtree(casa, ignore_errors=True)


def probar_comprimir():
    """🗜 «comprimir»: lo que crea lo entienden zipfile, tarfile y gzip de Python, abre lo que hacen ellos, y nada sale de la carpeta."""
    import gzip, io, tarfile, zipfile
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-comp-"))
    env = dict(ENV, CECE_HOME=str(casa / "casa"))
    d = casa / "trabajo"
    d.mkdir()
    def usar(**a):
        (casa / "p.json").write_text(json.dumps(a, ensure_ascii=False), encoding="utf-8")
        return prog(["__probar-comprimir", str(d), str(casa / "p.json")], env=env, timeout=240)
    largo = "carpeta con un nombre bastante largo/" * 4 + "y un archivo con su ñandú dentro.txt"
    que = {"uno.txt": b"a" * 5000, "src/dos ñ €.txt": "segunda línea — ñ\n".encode() * 300, "src/vacio.txt": b"", "src/" + largo: b"hondo",
           "src/azar.bin": os.urandom(9_000_000), "src/grande.txt": b"".join(b"linea %d de un registro\n" % i for i in range(400_000))}
    if os.name == "nt": que.pop("src/" + largo)  # (más de 260 letras con la carpeta temporal)
    for n, x in que.items():
        (d / n).parent.mkdir(parents=True, exist_ok=True)
        (d / n).write_bytes(x)
    (d / "src" / "hueca").mkdir()
    if os.name != "nt": (d / "uno.txt").chmod(0o755)
    arbol = lambda r: {p.relative_to(r).as_posix(): p.read_bytes() for p in r.rglob("*") if p.is_file()}
    try:
        for ext in ("zip", "tar", "tar.gz", "tgz"):
            c, t = usar(accion="crear", salida="src/paquete." + ext, rutas=["uno.txt", "src"])  # (dentro de lo que se comprime: no se mete a sí mismo)
            f = d / "src" / ("paquete." + ext)
            if ext == "zip":
                with zipfile.ZipFile(f) as z: malo, py = z.testzip(), {i.filename: z.read(i) for i in z.infolist() if not i.is_dir()}; hueca = "src/hueca/" in z.namelist(); anio = z.infolist()[0].date_time[0]
            else:
                with tarfile.open(f) as z: malo, py = None, {i.name: z.extractfile(i).read() for i in z.getmembers() if i.isfile()}; hueca = "src/hueca" in z.getnames(); anio = time.localtime(z.getmembers()[0].mtime).tm_year
            c2, t2 = usar(accion="abrir", ruta="src/paquete." + ext, destino="sale-" + ext)
            sale = d / ("sale-" + ext)
            comprobar(f"comprimir: .{ext}, lo entiende Python y vuelve igual", c or c2, f"{t}{t2}\npython {malo is None and py == que} vuelve {arbol(sale) == que} hueca {hueca and (sale / 'src' / 'hueca').is_dir()} "
                      f"fecha {anio == time.localtime().tm_year} ejecutable {os.name == 'nt' or os.access(sale / 'uno.txt', os.X_OK)} encoge {f.stat().st_size < sum(map(len, que.values())) * 0.75}", 0,
                      ["Created", f"({len(que)} files", "HECHO paquete." + ext, "Opened", "python True vuelve True hueca True fecha True ejecutable True"] + ([] if ext == "tar" else ["encoge True"]))
            f.unlink()
        c, t = usar(accion="crear", salida="g.txt.gz", rutas=["src/grande.txt"])
        c2, t2 = usar(accion="abrir", ruta="g.txt.gz")
        comprobar("comprimir: .gz de un archivo", c or c2, f"{t}{t2}\npython {gzip.decompress((d / 'g.txt.gz').read_bytes()) == que['src/grande.txt']} vuelve {(d / 'g.txt').read_bytes() == que['src/grande.txt']}", 0, ["python True vuelve True"])
        # Lo que hacen otros programas.
        with zipfile.ZipFile(d / "py.zip", "w", zipfile.ZIP_DEFLATED) as z:
            for n, x in que.items(): z.writestr(n, x)
        with tarfile.open(d / "py.tar.gz", "w:gz", format=tarfile.PAX_FORMAT) as z:
            for n in que: z.add(d / n, n)
        with tarfile.open(d / "gnu.tar", "w", format=tarfile.GNU_FORMAT) as z:
            for n in que: z.add(d / n, n)
        r = {n: (usar(accion="abrir", ruta=n), arbol(d / n.split(".")[0]) == que) for n in ("py.zip", "gnu.tar")}
        shutil.rmtree(d / "py")
        r["py.tar.gz"] = (usar(accion="abrir", ruta="py.tar.gz"), arbol(d / "py") == que)
        comprobar("comprimir: abre los .zip y .tar de otros, en una carpeta con su nombre", sum(x[0][0] for x in r.values()), "\n".join(x[0][1] for x in r.values()) + f"\nbien {[x[1] for x in r.values()]}", 0, ["bien [True, True, True]"])
        # Lo que ya hay no se pisa, si no se pide.
        (d / "py" / "uno.txt").write_bytes(b"lo mio")
        c, t = usar(accion="abrir", ruta="py.tar.gz")
        mio = (d / "py" / "uno.txt").read_bytes()
        c2, t2 = usar(accion="abrir", ruta="py.tar.gz", reemplazar=True)
        comprobar("comprimir: no pisa lo que ya hay, salvo que se pida", c or c2, f"{t}{t2}\nmio {mio} luego {(d / 'py' / 'uno.txt').read_bytes() == que['uno.txt']}", 0, [f"{len(que)} files were already in", "stayed as they were", "mio b'lo mio' luego True"])
        # 🛡 Nombres que apuntan fuera, y archivos rotos.
        with zipfile.ZipFile(d / "malo.zip", "w") as z:
            for n in ("../fuera1.txt", "a/../../fuera2.txt", "/fuera3.txt", "C:/fuera4.txt", ".. /fuera6.txt", "bien.txt"): z.writestr(n, b"x")
            z.writestr("..?fuera5.txt", b"x")
        b = (d / "malo.zip").read_bytes().replace(b"..?fuera5.txt", b"..\\fuera5.txt")
        (d / "malo.zip").write_bytes(b)
        with tarfile.open(d / "malo.tar", "w") as z:
            for n in ("../fuera7.txt", "bien.txt"):
                i = tarfile.TarInfo(n); i.size = 1; z.addfile(i, io.BytesIO(b"x"))
            i = tarfile.TarInfo("enlace"); i.type = tarfile.SYMTYPE; i.linkname = str(casa); z.addfile(i)
            i = tarfile.TarInfo("enlace/fuera8.txt"); i.size = 1; z.addfile(i, io.BytesIO(b"x"))
        c, t = usar(accion="abrir", ruta="malo.zip")
        c2, t2 = usar(accion="abrir", ruta="malo.tar", destino="malotar")
        dentro = sorted(arbol(d / "malo")) + sorted(arbol(d / "malotar"))
        fuera = [p.name for p in casa.rglob("*fuera*") if not (p.is_relative_to(d / "malotar") if hasattr(p, "is_relative_to") else str(p).startswith(str(d / "malotar")))]
        comprobar("comprimir: 🛡 nada sale de la carpeta («..», rutas enteras, unidades, enlaces)", c or c2, f"{t}{t2}\ndentro {dentro} fuera {fuera}", 0,
                  ["6 things couldn't be taken out", "points outside the folder", "dentro ['bien.txt', 'bien.txt', 'enlace/fuera8.txt'] fuera []"])
        b = bytearray((d / "py.zip").read_bytes())
        (d / "corto.zip").write_bytes(b[:len(b) // 2])
        b[60] ^= 0xFF
        (d / "roto.zip").write_bytes(b)
        g = (d / "g.txt.gz").read_bytes()
        (d / "corto.gz").write_bytes(g[:len(g) // 2])
        (d / "corto.tar").write_bytes((d / "gnu.tar").read_bytes()[:3_000_000])
        (d / "nada.zip").write_bytes(b"PK")
        (d / "texto.rar").write_bytes(b"Rar!")
        res = {n: usar(accion="abrir", ruta=n) for n in ("corto.zip", "roto.zip", "corto.gz", "corto.tar", "nada.zip", "texto.rar", "noesta.zip")}
        comprobar("comprimir: un archivo roto se dice (y no se da por bueno)", 0, "\n".join(f"{n}: {c} {t}" for n, (c, t) in res.items()), 0,
                  ["corto.zip: 1 ERROR: the zip is cut", "roto.zip: 0 Opened", "1 thing couldn't be taken out (", ": damaged)", "corto.gz: 1 ERROR: the gzip is cut", "corto.tar: 1 ERROR: the tar is cut", "nada.zip: 1 ERROR", "I don't know this format", "it doesn't exist"])
        # Un .zip viejo de Windows (página 850), y con contraseña.
        with zipfile.ZipFile(d / "viejo.zip", "w") as z: z.writestr("a?o.txt", b"x")
        (d / "viejo.zip").write_bytes((d / "viejo.zip").read_bytes().replace(b"a?o.txt", b"a\xa4o.txt"))
        c, t = usar(accion="abrir", ruta="viejo.zip")
        comprobar("comprimir: la ñ de un .zip viejo de Windows", c, f"{t}\n{sorted(arbol(d / 'viejo'))}", 0, ["['año.txt']"])
        malas = [usar(accion="crear", salida="x.7z", rutas=["uno.txt"]), usar(accion="crear", salida="x.gz", rutas=["src"]), usar(accion="crear", salida="x.zip", rutas=["noesta"]), usar(accion="crear", salida="x.zip"), usar(accion="otra")]
        comprobar("comprimir: lo que no se puede, se explica (y no deja nada a medias)", 0, "\n".join(f"{c} {t}" for c, t in malas) + f"\n{[p.name for p in d.iterdir() if p.name.startswith('x.') or p.suffix == '.tmp']}", 0,
                  ["unknown format", "holds one file", "it doesn't exist", "«rutas» is missing", "must be crear", "\n[]"])
    finally:
        shutil.rmtree(casa, ignore_errors=True)


def probar_usos():
    """🎯 Para qué vas a usar Cece: el test de la primera vez, tres cosas como mucho (en la terminal, como lo lanza el instalador, y en el panel)."""
    import http.client
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-usos-"))
    def env_de(n, ram="16|12", gpu="", **mas): return dict(ENV, CECE_HOME=str(casa / n), CECE_PRUEBA_RAM=ram, CECE_PRUEBA_GPUS=gpu or "Radeon 780M|Vulkan|1|1", NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", **mas)
    def guardado(n):
        try: return json.loads((casa / n / "UserAndChats" / "config.json").read_text(encoding="utf-8")).get("uso", "sin preguntar")
        except OSError: return "sin preguntar"
    srv = None
    try:
        c, s = prog(["quiz"], env=env_de("a"), entrada="1 2 3 4\n9\n\n")
        comprobar("test de uso: cuatro no se puede, un número que no hay tampoco; con Intro se salta", c, s + str(guardado("a")), 0, ["You chose 4: 3 at most", "I don't understand «9»", "Whenever you want: cece quiz", "[]"], no_espera=["For you"])
        c, s = prog(["quiz"], env=env_de("b"), entrada="1, 3 4\n")
        comprobar("test de uso: tres cosas, y recomienda un modelo que quepa", c, s + str(guardado("b")), 0, ["✓ 💻 Programming · 🤖 An agent", "For you: Qwen3.5 9B", "cece install qwen3.5-9b", "['programar', 'agente', 'crear']"])
        c, s = prog(["test", "estudiar", "voz"], env=env_de("b", "64|50", "NVIDIA GeForce RTX 5090|CUDA|32|0"))
        c2, s2 = prog(["quiz", "chat", "code", "agent", "api"], env=env_de("b"))
        c3, s3 = prog(["quiz", "1"], env=env_de("c", "4|3"))
        comprobar("test de uso: dicho en la orden, en español o en inglés; y un equipo muy justo", c or c3 or c2 - 1, s + s2 + str(guardado("b")) + s3, 0,
                  ["📝 Writing and studying · 🎤 Talking out loud", "Qwen3.6 35B-A3B", "You chose 4: 3 at most", "['escribir', 'voz']", "very short of memory"])
        c, s = prog(["quiz", "--primera"], env=env_de("d"), entrada="1\n")
        comprobar("test de uso: el instalador no pregunta si no hay nadie delante", c, f"«{s.strip()}» {guardado('d')}", 0, ["«» sin preguntar"])
        if os.name != "nt":  # con una terminal de verdad, como en la instalación
            import pty
            def en_terminal(n, teclas):
                pid, fd = pty.fork()
                if pid == 0: os.execve(PROGRAMA, [PROGRAMA, "quiz", "--primera", "--sin-color"], env_de(n, "4|3"))
                out, fin, pend = b"", time.time() + 60, teclas
                while time.time() < fin:
                    try: x = os.read(fd, 4096)
                    except OSError: break
                    if not x: break
                    out += x
                    if pend and b"Your numbers" in out: os.write(fd, pend); pend = b""
                os.close(fd)
                return os.waitstatus_to_exitcode(os.waitpid(pid, 0)[1]) if hasattr(os, "waitstatus_to_exitcode") else os.waitpid(pid, 0)[1], out.decode("utf-8", "replace")
            c, s = en_terminal("e", b"2 7\n")
            c2, s2 = en_terminal("e", b"")
            comprobar("test de uso: al instalar pregunta una vez, y ya no más", c or c2, f"{s}\n{guardado('e')}\notra vez «{s2.strip()}»", 0, ["Choose up to 3", "💬 Chatting · 🎤 Talking out loud", "['chatear', 'voz']", "otra vez «»"])
        with socket.socket() as x:
            x.bind(("127.0.0.1", 0)); puerto = x.getsockname()[1]
        srv = subprocess.Popen([PROGRAMA, "serve", "--port", str(puerto), "--sin-movil", "--sin-color"], env=env_de("p"), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        token = ""
        def pedir(metodo, ruta, cuerpo=None):
            h = http.client.HTTPConnection("127.0.0.1", puerto, timeout=60)
            try:
                h.request(metodo, ruta, json.dumps(cuerpo) if cuerpo is not None else None, {"Content-Type": "application/json", "X-Cece-Token": token})
                r = h.getresponse()
                return r.status, r.read().decode("utf-8", "replace")
            except OSError as e: return 0, str(e)
            finally: h.close()
        for _ in range(120):
            if pedir("GET", "/health")[0] == 200: break
            time.sleep(0.5)
        sin = pedir("GET", "/api/uso")[0]
        token = re.search(r'const TOKEN = "([^"]+)"', pedir("GET", "/")[1]).group(1)
        u0 = json.loads(pedir("GET", "/api/uso")[1])
        malos = [pedir("POST", "/api/uso", x)[0] for x in ({"elegidas": ["programar", "chatear", "agente", "crear"]}, {"elegidas": []}, {"elegidas": ["volar"]}, {"elegidas": ["ver", "ver"]}, {"elegidas": [3]}, {})]
        nada = guardado("p")
        u1 = json.loads(pedir("POST", "/api/uso", {"elegidas": ["chatear", "escribir"]})[1])
        u2 = json.loads(pedir("POST", "/api/uso", {"saltar": True})[1])
        u3 = json.loads(pedir("POST", "/api/uso", {"elegidas": ["programar", "ver", "crear"]})[1])
        comprobar("test de uso: en el panel, tres como mucho (y lo comprueba el servidor)", 0,
                  f"sin llave {sin} · {u0['preguntar']} {u0['max']} {len(u0['opciones'])} {u0['elegidas']} · malos {malos} {nada}\n{u1['preguntar']} {u1['elegidas']} {u1['modo']} {u1['modelo']}\nsaltar {u2['elegidas']} · {u3['elegidas']} {u3['modo']} {guardado('p')}", 0,
                  ["sin llave 403 · True 3 8 [] · malos [400, 400, 400, 400, 400, 400] sin preguntar", "False ['chatear', 'escribir'] chat {'id': 'qwen3.5-9b'", "saltar ['chatear', 'escribir'] · ['programar', 'ver', 'crear'] estandar ['programar', 'ver', 'crear']"])
    finally:
        if srv:
            srv.terminate()
            try: srv.wait(20)
            except subprocess.TimeoutExpired: srv.kill()
        shutil.rmtree(casa, ignore_errors=True)


def probar_descarga(modelo):
    """🔁 Una descarga a la que se le corta la conexión varias veces acaba sola y entera, y un 404 no la deja esperando."""
    datos = pathlib.Path(modelo).read_bytes()
    pedidos = []

    class Corta(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass

        def do_GET(self):
            if "noexiste" in self.path:
                self.send_error(404)
                return
            m = re.match(r"bytes=(\d+)-", self.headers.get("Range") or "")
            desde = int(m.group(1)) if m else 0
            pedidos.append(desde)
            self.send_response(206 if m else 200)
            if m: self.send_header("Content-Range", f"bytes {desde}-{len(datos) - 1}/{len(datos)}")
            self.send_header("Content-Length", str(len(datos) - desde))
            self.end_headers()
            # Las cuatro primeras veces se corta: dos de golpe (curl 56) y dos cerrando antes de tiempo (curl 18).
            n = len(pedidos)
            fin = len(datos) if n > 4 else min(len(datos), desde + len(datos) // 6)
            self.wfile.write(datos[desde:fin])
            self.wfile.flush()
            if n <= 4 and n % 2 == 1:
                time.sleep(0.3)
                self.connection.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("hh" if os.name == "nt" else "ii", 1, 0))
            self.close_connection = True
            if n <= 4 and n % 2 == 1: self.connection.close()

        def finish(self):
            try: super().finish()
            except (OSError, ValueError): pass

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Corta)
    srv.handle_error = lambda *a: None
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    base = f"http://127.0.0.1:{srv.server_address[1]}"
    casa = tempfile.mkdtemp(prefix="cece-descarga-")
    env = dict(ENV, CECE_HOME=casa, CECE_PRUEBA_SIN_ESPERA="1", NO_PROXY="127.0.0.1", no_proxy="127.0.0.1")
    try:
        c, s = prog(["instalar", f"{base}/cortado.gguf", "--si"], env=env, timeout=300)
        bajado = next(iter(pathlib.Path(casa).rglob("cortado.gguf")), None)
        entero = bajado is not None and bajado.read_bytes() == datos and not list(pathlib.Path(casa).rglob("*.part"))
        sigue = len(pedidos) == 5 and all(a < b for a, b in zip(pedidos, pedidos[1:]))
        comprobar("descarga: 4 cortes de la red y sigue sola por donde iba", c, s + f"\n· pedidos: {pedidos} · entero: {'sí' if entero else 'no'} · sigue: {'sí' if sigue else 'no'}",
                  0, ["entero: sí", "sigue: sí"], ["There's no Internet", "was cut"])
        c, s = prog(["instalar", "http://127.0.0.1:9/nada.gguf", "--si"], env=env, timeout=300)
        comprobar("descarga: sin red lo dice una vez de cada rato, espera y, si no vuelve, lo deja guardado", c, s + f"\n· avisos: {s.count('There' + chr(39) + 's no Internet right now')}", 1, ["There's no Internet right now", "no Internet for a long time", "· avisos: 8"])
        c, s = prog(["instalar", f"{base}/noexiste.gguf", "--si"], env=env, timeout=120)
        comprobar("descarga: un 404 se dice y no espera para siempre", c, s, None, ["isn't on the server (HTTP 404)"])
    finally:
        srv.shutdown()
        shutil.rmtree(casa, ignore_errors=True)


MAGNITUDE_DE_MENTIRA = r'''#!/usr/bin/env python3
import http.server, json, os, sys, time
a = sys.argv[1:]
v = lambda n, d="": a[a.index(n) + 1] if n in a else d
raro = os.environ.get("MENTIRA_RARO")
if "--list-devices" in a:  # (una NVIDIA sale por CUDA y por Vulkan, con el mismo uuid)
    if raro == "antiguo": print("error: unexpected argument '--list-devices' found", file=sys.stderr); sys.exit(2)
    d = lambda s, n, b, k, no=None: {"selector": s, "name": n, "backend": b, "kind": k, "driver": "x", "memory_bytes": 8 << 30, "shares_host_memory": k == "integrated", "unusable": no}
    print(json.dumps({"devices": [d("host-cpu", "CPU", "host-cpu", "cpu"), d("cuda:aa", "NVIDIA GeForce RTX 5060 Laptop GPU", "cuda", "discrete", "no CUDA compiler" if raro != "cuda" else None),
                                  d("vulkan:aa", "NVIDIA GeForce RTX 5060 Laptop GPU", "vulkan", "discrete"),
                                  d("vulkan:bb", "AMD Radeon 780M Graphics (RADV PHOENIX)", "vulkan", "integrated", "it has no subgroup of 32" if raro == "radeon" else None)], "diagnostics": []}))
    sys.exit(0)
if raro == "varias" and "," in v("--device"):
    open(os.environ["REGISTRO_MENTIRA"], "a").write(f"falla {v('--device')}\n")
    print("magnitude-engine: mesh boundary between vulkan and vulkan is unsupported", file=sys.stderr); sys.exit(1)
ds = v("--device").split(",")
if ds[0] not in ("auto", "cpu"):
    if raro == "una" and len(ds) > 1: print(f"magnitude-engine: devices {ds[0]} split 100\nmagnitude-engine: one device: sharing the model would be slower", file=sys.stderr)
    else: print(f"magnitude-engine: devices {','.join(ds)} split {'65,35' if len(ds) > 1 else '100'}", file=sys.stderr)
    sys.stderr.flush()
open(os.environ["REGISTRO_MENTIRA"], "a").write(f"{'vision' if '--projector' in a else 'sin'} {v('--method')} {v('--context-tokens')} {v('--device')}\n")
if raro == "pesos" or (raro == "vision" and "--projector" in a):
    print("magnitude-engine: " + ('weight "token_embd.weight" must be a matrix, received [1, 1, 202048, 6656]' if raro == "pesos" else
                                  'projector type "muse-glimmer-1.5" is not one of ["muse-glimmer"]'), file=sys.stderr)
    sys.exit(1)
if ("--projector" in a and not os.environ.get("MENTIRA_VE")) or v("--method") != "plain":
    print("magnitude-engine: load Preparing\nmagnitude-engine: coopmat_attention largest error 0.0001 relative error 0.002", file=sys.stderr)
    print("magnitude-engine: execution planning in device-memory: 8000000000 bytes are required but 6900000000 are available\nmagnitude-engine: load Preparing", file=sys.stderr)
    sys.exit(1)
time.sleep(float(os.environ.get("MENTIRA_TARDA") or 0))
class S(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"
    def log_message(self, *x): pass
    def do_GET(self):
        self.send_response(200); self.end_headers(); self.wfile.write(b"{}")
    def do_POST(self):
        j = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        if j.get("reasoning_effort") == "medium":
            d = json.dumps({"error": {"message": "reasoning effort medium is unsupported for this model; supported values: low, high, xhigh"}}).encode()
            self.send_response(400); self.send_header("Content-Length", str(len(d))); self.end_headers(); self.wfile.write(d)
            return
        self.send_response(200); self.send_header("Content-Type", "text/event-stream"); self.end_headers()
        c = j["messages"][-1]["content"]
        ultimo = c if isinstance(c, str) else " ".join(x.get("text", "") for x in c)
        fotos = 0 if isinstance(c, str) else sum(x["type"] == "image_url" for x in c)
        todo, fin, espera = ["esfuerzo ", str(j.get("reasoning_effort")), " y responde"], "stop", 0
        if "CAMBIA" in ultimo: todo = ["vale, ", "cambio"]
        elif "Your answer was cut" in ultimo: todo = ["cinco seis siete ", "ocho nueve diez y ", "ya está."]
        elif "[From the internet" in ultimo: todo = ["La página dice: ", "Hola, señor." if "Hola, señor" in ultimo else "nada"]
        elif "LARGO" in ultimo: todo, fin = ["uno dos tres cuatro cinco ", "seis siete ocho nueve diez"], "length"
        elif "LENTO" in ultimo: todo, espera = [f"trozo{i} " for i in range(24)], 0.25
        elif "BUSCA " in ultimo:
            todo = ["<tool_call>\n" + json.dumps({"name": "leer_web", "arguments": {"url": ultimo.split("BUSCA ")[1].split()[0]}}) + "\n</tool_call>"]
        elif fotos: todo = [f"veo {fotos} imagen"]
        for t in todo:
            self.wfile.write(("data: " + json.dumps({"choices": [{"index": 0, "delta": {"content": t}}]}) + "\n\n").encode())
            self.wfile.flush()
            if espera: time.sleep(espera)
        self.wfile.write(("data: " + json.dumps({"choices": [{"index": 0, "delta": {}, "finish_reason": fin}]}) + "\n\n").encode())
        self.wfile.write(b"data: [DONE]\n\n")
http.server.ThreadingHTTPServer(("127.0.0.1", int(v("--port"))), S).serve_forever()
'''


def probar_versiones(repo):
    """📌 Los commits fijados de los motores son los mismos en todos los sitios donde se escriben."""
    leer = lambda *p: repo.joinpath(*p).read_text(encoding="utf-8")
    ik = [re.search(r'set\(CECE_IK_COMMIT "([0-9a-f]{40})"\)', leer(d, "CMakeLists.txt")).group(1) for d in ("lector-ik", "ik-servidor")]
    ik.append(re.search(r'kIkVersion = "([0-9a-f]+)"', leer("src", "motor_ik.hpp")).group(1))
    mag = [re.search(r"set\(CECE_MAGNITUDE_COMMIT ([0-9a-f]{40})\)", leer("CMakeLists.txt")).group(1),
           re.search(r'kMagnitudeVersion = "([0-9a-f]+)(?:-\d+)?"', leer("src", "motor_magnitude.hpp")).group(1)]
    comprobar("los commits fijados de los motores coinciden", 0 if ik[0] == ik[1] and ik[0].startswith(ik[2]) and mag[0].startswith(mag[1]) else 1, f"{ik} {mag}", 0)


# Un portátil como muchos: una NVIDIA (que ven CUDA y Vulkan) y la integrada de AMD.
RTX = "NVIDIA GeForce RTX 5060 Laptop GPU|CUDA|8.5|0|0000:01:00.0|aa;NVIDIA GeForce RTX 5060 Laptop GPU|Vulkan|8.5|0|0000:01:00.0|aa"
RADEON = "AMD Radeon(TM) 780M Graphics|Vulkan|8|1|0000:65:00.0|bb"


def probar_graficas(modelo):
    """🎮 Elegir la gráfica: una, la otra o las dos, por su número o su nombre, y que Cece Gigant Model Motor reciba esas."""
    if os.name == "nt":
        return
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-graficas-"))
    (casa / "m").mkdir()
    shutil.copy(modelo, casa / "m" / "grande.gguf")
    falso = casa / "magnitude"
    falso.write_text(MAGNITUDE_DE_MENTIRA, encoding="utf-8")
    falso.chmod(0o755)
    reg = casa / "arranques.txt"
    env = dict(ENV, CECE_HOME=str(casa / "datos"), CECE_MAGNITUDE=str(falso), CECE_PRUEBA_SIN_SITIO="1", CECE_PRUEBA_GPUS=RTX + ";" + RADEON, CECE_SIN_DFLASH="1",
               REGISTRO_MENTIRA=str(reg), NO_PROXY="127.0.0.1", no_proxy="127.0.0.1")
    ajuste = lambda: json.loads((casa / "datos" / "UserAndChats" / "config.json").read_text(encoding="utf-8")).get("opciones", {}).get("gpu", "")

    def con(*a, **e):  # abre el chat y devuelve lo que dijo y con qué gráficas arrancó Cece Gigant Model Motor
        reg.write_text("")
        for f in (casa / "datos" / "perfiles").glob("*magnitude*.json"):
            f.unlink()
        c, s = prog(["chat", str(casa / "m" / "grande.gguf"), "--motor", "magnitude-solo", "--pensar", "no", "--sin-revisar", "--max", "24", *a], env=dict(env, **e), entrada="hola\n", timeout=300)
        return c, s + "\n· gráficas: " + " | ".join(x.split()[-1] for x in reg.read_text().splitlines())
    try:
        c, s = prog(["gpu"], env=env)
        comprobar("cece gpu: enseña las dos, la que se usa y si Cece Gigant Model Motor puede con ellas", c, s, 0,
                  ["▶ 0", "NVIDIA GeForce RTX 5060 Laptop GPU", "1  AMD Radeon 780M Graphics", "uses the RAM", "Cece Gigant Model Motor ✓", "Now: NVIDIA GeForce RTX 5060 Laptop GPU (automatic)", "cece gpu both"])
        c, s = con()
        comprobar("sin elegir: la dedicada, y se le dice a Cece Gigant Model Motor", c, s, 0, ["y responde", "gráficas: vulkan:aa"])
        c, s = con(CECE_PRUEBA_GPUS=RTX)
        comprobar("con una sola NVIDIA: por Vulkan", c, s, 0, ["y responde", "gráficas: vulkan:aa"])
        c, s = con(CECE_PRUEBA_GPUS=RADEON)
        comprobar("con una sola gráfica que no es NVIDIA no hay nada que decir", c, s, 0, ["y responde", "gráficas: auto"])
        c, s = con(MENTIRA_RARO="antiguo")
        comprobar("sin elegir, y un Cece Gigant Model Motor de antes: como siempre", c, s, 0, ["y responde", "gráficas: auto"], no_espera=["can't be told"])
        c, s = prog(["gpu", "both"], env=env)
        comprobar("cece gpu both", c, s + ajuste(), 0, ["runs on: NVIDIA GeForce RTX 5060 Laptop GPU + AMD Radeon 780M Graphics", "NVIDIA GeForce RTX 5060 Laptop GPU,AMD Radeon 780M Graphics", "20 minutes"])
        c, s = con()
        comprobar("las dos: Cece Gigant Model Motor las recibe y se cuenta el reparto", c, s, 0, ["y responde", "gráficas: vulkan:aa,vulkan:bb", "🎮 NVIDIA GeForce RTX 5060 Laptop GPU 65% + AMD Radeon 780M Graphics 35%"])
        c, s = con(MENTIRA_RARO="una")
        comprobar("las dos, pero Cece Gigant Model Motor usa una: se dice por qué", c, s, 0, ["Only NVIDIA GeForce RTX 5060 Laptop GPU", "would be slower"])
        c, s = con(MENTIRA_RARO="varias")
        comprobar("si no puede repartirlo, con la primera sola", c, s, 0, ["with NVIDIA GeForce RTX 5060 Laptop GPU alone", "y responde", "gráficas: vulkan:aa,vulkan:bb | vulkan:aa"])
        c, s = con(MENTIRA_RARO="radeon")
        comprobar("si no puede con una de las dos, lo dice y va con la otra", c, s, 0, ["Cece Gigant Model Motor can't use AMD Radeon 780M Graphics: it has no subgroup of 32", "y responde", "gráficas: vulkan:aa"])
        c, s = con(MENTIRA_RARO="cuda")
        comprobar("aunque tenga CUDA, la NVIDIA va por Vulkan", c, s, 0, ["y responde", "gráficas: vulkan:aa,vulkan:bb"])
        c, s = con(MENTIRA_RARO="cuda", CECE_GIGANT_CUDA="1")
        comprobar("CECE_GIGANT_CUDA=1: por CUDA", c, s, 0, ["y responde", "gráficas: cuda:aa,vulkan:bb"])
        c, s = prog(["gpu", "radeon"], env=env)
        comprobar("cece gpu radeon", c, s + ajuste(), 0, ["runs on: AMD Radeon 780M Graphics", "AMD Radeon 780M Graphics"], no_espera=["NVIDIA"])
        c, s = con()
        comprobar("solo la integrada", c, s, 0, ["y responde", "gráficas: vulkan:bb"])
        c, s = con("--gpu", "0")
        comprobar("--gpu 0 en la orden manda sobre lo guardado", c, s, 0, ["y responde", "gráficas: vulkan:aa"])
        c, s = con("--gpu", "rtx, 780m")
        comprobar("--gpu con nombres", c, s, 0, ["gráficas: vulkan:aa,vulkan:bb"])
        c, s = con(MENTIRA_RARO="antiguo")
        comprobar("un Cece Gigant Model Motor de antes: no sabe elegir, y se dice", c, s, 0, ["can't be told which graphics card", "y responde", "gráficas: auto"])
        c, s = con(MENTIRA_RARO="radeon")
        comprobar("la elegida no le vale a Cece Gigant Model Motor: por qué, y otro motor", c, s, 0, ["Cece Gigant Model Motor can't use the graphics card you chose (AMD Radeon 780M Graphics: it has no subgroup of 32)"])
        # Un portátil con batería apaga la dedicada: se avisa y se sigue con lo que hay, sin perder lo elegido.
        prog(["gpu", "0"], env=env)
        solo_radeon = dict(CECE_PRUEBA_GPUS=RADEON)
        c, s = con(**solo_radeon)
        comprobar("la elegida no está ahora: se avisa y va con la otra", c, s + ajuste(), 0,
                  ["isn't there now: NVIDIA GeForce RTX 5060 Laptop GPU", "on battery", "Using AMD Radeon 780M Graphics", "y responde", "NVIDIA GeForce RTX 5060 Laptop GPU"])
        # 🚫 Si se sabe qué le pasa (Windows la paró, está apagada…), se dice, y qué hacer.
        parada = dict(solo_radeon, CECE_PRUEBA_PARADAS="NVIDIA GeForce RTX 5060 Laptop GPU|43|0")
        c, s = con(**parada)
        comprobar("la elegida la paró Windows: por qué y qué hacer", c, s, 0,
                  ["isn't there now: NVIDIA GeForce RTX 5060 Laptop GPU — Windows stopped it (error 43", "Restart the computer", "Using AMD Radeon 780M Graphics", "y responde"], ["on battery"])
        prog(["gpu", "auto"], env=env)
        c, s = con(**parada)
        comprobar("sin elegir ninguna, la dedicada parada se dice al abrir un modelo", c, s, 0,
                  ["⚠ NVIDIA GeForce RTX 5060 Laptop GPU: Windows stopped it (error 43", "Meanwhile, it uses AMD Radeon 780M Graphics", "y responde"])
        c, s = con(**dict(parada, CECE_PRUEBA_PARADAS="NVIDIA GeForce RTX 5060 Laptop GPU|0|0;NVIDIA GeForce GTX 1060|0|0"))
        comprobar("la de dentro de un portátil, apagada con el cargador puesto: se dice qué mirar (y una externa que no está, no)", c, s, 0,
                  ["⚠ NVIDIA GeForce RTX 5060 Laptop GPU: it's off, even with the charger plugged in", "set the GPU mode to hybrid", "y responde"], ["GTX 1060"])
        c, s = prog(["gpu"], env=dict(env, **parada))
        comprobar("cece gpu: también la que no va, con su motivo", c, s, 0, ["▶ 0  AMD Radeon 780M Graphics", "🚫 NVIDIA GeForce RTX 5060 Laptop GPU", "error 43"])
        c, s = prog(["gpu", "both"], env=dict(env, **dict(parada, CECE_PRUEBA_PARADAS="NVIDIA GeForce RTX 5060 Laptop GPU|0|1")))
        comprobar("elegir las dos con la RTX apagada: se guardan las dos", c, s + ajuste(), 0,
                  ["✓ Saved: NVIDIA GeForce RTX 5060 Laptop GPU,AMD Radeon 780M Graphics", "Plug in the charger", "NVIDIA GeForce RTX 5060 Laptop GPU,AMD Radeon 780M Graphics"])
        c, s = con(CECE_PRUEBA_PARADAS="NVIDIA GeForce RTX 5060 Laptop GPU|0|1;Intel(R) UHD Graphics|28|0")
        comprobar("y cuando vuelve, corre en las dos, sin avisar de lo que no importa", c, s, 0, ["y responde", "gráficas: vulkan:aa,vulkan:bb"], ["isn't there now", "it's off", "no driver"])
        c, s = prog(["gpu", "none"], env=env)
        comprobar("cece gpu none: solo la CPU", c, s + ajuste(), 0, ["runs on: the CPU", "none"])
        c, s = con()
        comprobar("ninguna: Cece Gigant Model Motor va con la CPU", c, s, 0, ["y responde", "gráficas: cpu"])
        c, s = prog(["settings", "gpu", "0,1"], env=env)
        comprobar("settings gpu 0,1 se guarda por nombre", c, s + ajuste(), 0, ["NVIDIA GeForce RTX 5060 Laptop GPU,AMD Radeon 780M Graphics"])
        c, s = prog(["gpu", "auto"], env=env)
        comprobar("cece gpu auto", c, s + "·" + ajuste() + "·", 0, ["(automatic)", "··"])
        c, s = prog(["gpu", "rtx 9090"], env=env)
        comprobar("una que no hay: lo dice y no cambia nada", c, s + "·" + ajuste() + "·", 1, ["I can't see «rtx 9090»", "··"])
        # Dos iguales y nombres parecidos.
        dos = "NVIDIA GeForce RTX 3090|CUDA|24|0|0000:01:00.0|a1;NVIDIA GeForce RTX 3090|CUDA|24|0|0000:02:00.0|a2;NVIDIA GeForce RTX 3090 Ti|CUDA|24|0|0000:03:00.0|a3"
        c, s = prog(["gpu", "1"], env=dict(env, CECE_PRUEBA_GPUS=dos))
        c2, s2 = prog(["gpu"], env=dict(env, CECE_PRUEBA_GPUS=dos))
        comprobar("dos tarjetas iguales: se distinguen por su número", c or c2, s2 + ajuste(), 0, ["NVIDIA GeForce RTX 3090 #2", "▶ 1  NVIDIA GeForce RTX 3090 #2", "  0  NVIDIA GeForce RTX 3090 #1"], no_espera=["▶ 0", "▶ 2"])
    finally:
        shutil.rmtree(casa, ignore_errors=True)


# Un servidor de ik_llama.cpp con CUDA, de mentira: apunta con qué tarjetas lo arrancan.
IK_DE_MENTIRA = r'''#!/usr/bin/env python3
import http.server, json, os, sys, time
a = sys.argv[1:]
v = lambda n, d="": a[a.index(n) + 1] if n in a else d
open(os.environ["REGISTRO_MENTIRA"], "a").write(f"capas={v('-ngl')} dev={v('-dev', 'todas')} cuda={os.environ.get('CUDA_VISIBLE_DEVICES', 'libre')} ctx={v('-c')} ojos={'--mmproj' in a} "
    f"tabla={'--defer-ple' in a} ot={'-ot' in a} calienta={'--no-warmup' not in a} copia={'GGML_CUDA_NO_PINNED_WEIGHTS' not in os.environ}\n")
class S(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"
    def log_message(self, *x): pass
    def do_GET(self): self.send_response(200); self.end_headers(); self.wfile.write(b"{}")
    def do_POST(self):
        d = json.loads(self.rfile.read(int(self.headers["Content-Length"])) or b"{}")
        partes = [x for m in d.get("messages", []) if isinstance(m.get("content"), list) for x in m["content"]]
        dicho = " ".join(x.get("text", "") for x in partes)
        if any(x.get("type") == "image_url" for x in partes): open(os.environ["REGISTRO_MENTIRA"], "a").write("mira: " + dicho.replace("\n", " ") + "\n")
        self.send_response(200); self.send_header("Content-Type", "text/event-stream"); self.end_headers()
        for t, fin in ((("un gato ", None), ("azul", None), ("", "stop")) if partes else (("hola de ", None), ("ik", None), ("", "stop"))) if "LENTO" not in dicho else [(f"trozo{i} ", None) for i in range(200)]:
            if "LENTO" in dicho: time.sleep(0.1)
            self.wfile.write(("data: " + json.dumps({"choices": [{"index": 0, "delta": {"content": t} if t else {}, "finish_reason": fin}]}) + "\n\n").encode())
        self.wfile.write(b"data: [DONE]\n\n")
http.server.ThreadingHTTPServer(("127.0.0.1", int(v("--port"))), S).serve_forever()
'''


def probar_graficas_ik(modelo):
    """🎮 ik_llama.cpp solo usa las NVIDIA: con una de dos, esa; con otra tarjeta o ninguna, que no toque la NVIDIA; con las dos, se dice."""
    if os.name == "nt":
        return
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-graficas-ik-"))
    falso = casa / "cece-ik-servidor"
    falso.write_text(IK_DE_MENTIRA, encoding="utf-8")
    falso.chmod(0o755)
    (casa / "cece-ik-servidor.gpu").write_text("cuda")
    shutil.copy(modelo, casa / "grande.gguf")
    reg = casa / "arranques.txt"
    env = dict(ENV, CECE_HOME=str(casa / "datos"), CECE_IK_SERVIDOR=str(falso), CECE_SIN_DFLASH="1", REGISTRO_MENTIRA=str(reg), NO_PROXY="127.0.0.1", no_proxy="127.0.0.1")
    env.pop("CUDA_VISIBLE_DEVICES", None)
    dos = "NVIDIA GeForce RTX 3090|CUDA|24|0|0000:01:00.0|a1;NVIDIA GeForce RTX 4090|CUDA|24|0|0000:02:00.0|a2"

    def con(gpus, *a):
        reg.write_text("")
        c, s = prog(["chat", str(casa / "grande.gguf"), "--motor", "ik", "--pensar", "no", "--sin-revisar", "--max", "8", *a], env=dict(env, CECE_PRUEBA_GPUS=gpus), entrada="hola\n", timeout=300)
        return c, s + "\n· " + reg.read_text()
    try:
        c, s = con(RTX + ";" + RADEON)
        comprobar("ik: sin elegir, la NVIDIA", c, s, 0, ["hola de ik", "capas=999 dev=todas cuda=libre"], ["only uses NVIDIA"])
        c, s = con(dos, "--gpu", "4090")
        comprobar("ik: con dos NVIDIA, solo la elegida", c, s, 0, ["hola de ik", "capas=999 dev=CUDA1 cuda=libre"])
        c, s = con(dos, "--gpu", "both")
        comprobar("ik: con dos NVIDIA, las dos", c, s, 0, ["hola de ik", "capas=999 dev=todas cuda=libre"], ["only uses NVIDIA"])
        c, s = con(RTX + ";" + RADEON, "--gpu", "radeon")
        comprobar("ik: con la Radeon elegida no toca la NVIDIA, y lo dice", c, s, 0, ["hola de ik", "capas=0 dev=todas cuda=-1", "only uses NVIDIA cards, so with the one you chose (AMD Radeon 780M Graphics)"])
        c, s = con(RTX + ";" + RADEON, "--gpu", "both")
        comprobar("ik: con las dos, dice que va sin la Radeon", c, s, 0, ["hola de ik", "capas=999 dev=todas cuda=libre", "goes without the AMD Radeon 780M Graphics"])
        c, s = con(RTX + ";" + RADEON, "--gpu", "none")
        comprobar("ik: solo la CPU de verdad", c, s, 0, ["hola de ik", "capas=0 dev=todas cuda=-1"])
        # 📖 Con una tabla Engram también va la gráfica (la tabla, en su archivo: antes pedía dos cosas que ik_llama.cpp no junta), y lo
        # que no cabe se lee del disco: ni se copia a la RAM ni se pasa entero antes de empezar.
        d = pathlib.Path(modelo).read_bytes()
        nombre = next((x for x in (b"blk.0.ffn_gate_shexp.weight", b"blk.0.ffn_norm_exps.weight\0") if d.count(x)), b"")
        if nombre:
            (casa / "tabla.gguf").write_bytes(d.replace(nombre, b"per_layer_token_embd.weight"))
            reg.write_text("")
            c, s = prog(["chat", str(casa / "tabla.gguf"), "--motor", "ik", "--pensar", "no", "--sin-revisar", "--max", "8"], env=dict(env, CECE_PRUEBA_GPUS=RTX, CECE_PRUEBA_SIN_SITIO="1"), entrada="hola\n", timeout=300)
            comprobar("ik: con una tabla Engram usa la gráfica, y lo que no cabe se queda en el disco", c, s + "\n· " + reg.read_text(), 0, ["hola de ik", "capas=999", "tabla=True ot=False calienta=False copia=False"], ["didn't start like that"])
    finally:
        shutil.rmtree(casa, ignore_errors=True)


def otro_disco():
    """Una carpeta de otro disco de verdad (en Linux, el de la memoria); si no hay, una carpeta cualquiera."""
    for d in ("/dev/shm", "/run/shm"):
        if os.path.isdir(d) and os.access(d, os.W_OK) and os.stat(d).st_dev != os.stat(tempfile.gettempdir()).st_dev and shutil.disk_usage(d).free > 5 << 30:
            return pathlib.Path(tempfile.mkdtemp(prefix="cece-disco-", dir=d))
    return pathlib.Path(tempfile.mkdtemp(prefix="cece-disco-"))


def probar_discos(modelo):
    """💽 Elegir el disco y llevar los modelos de uno a otro: sin perder nada, también si el disco se desconecta o se corta a medias."""
    casa, otro = pathlib.Path(tempfile.mkdtemp(prefix="cece-casa-")), otro_disco()
    env = dict(ENV, CECE_HOME=str(casa), CECE_PRUEBA_DISCOS=f"{casa}|Windows|NVMe SSD;{otro}|Datos|hard disk")
    env.pop("CECE_MODELOS", None)
    cat = lambda: json.loads((casa / "catalogo.json").read_text(encoding="utf-8"))["modelos"]
    ins = lambda i: next((m["instalado"] for m in cat() if m["id"] == i and "instalado" in m), {})
    ajuste = lambda: json.loads((casa / "UserAndChats" / "config.json").read_text(encoding="utf-8")).get("opciones", {}).get("disco", "")
    en = lambda *p: str(otro.joinpath("cece-local-ai", "Modelos", *p))
    hay = lambda p: "hay" if pathlib.Path(p).exists() else "no hay"
    try:
        m = casa / "Modelos" / "grande"
        m.mkdir(parents=True)
        shutil.copy(modelo, m / "grande.gguf")
        prog(["models"], env=env)
        prog(["install", str(m / "grande.gguf")], env=env)
        for n in (".storage-probe", ".lock"):  # (los archivos de trabajo que deja Cece Gigant Model Motor junto al modelo)
            (m / n).write_bytes(b"x" * 1000)
        shutil.copy(modelo, casa / "Modelos" / "suelto.gguf")
        c, s = prog(["disk"], env=env)
        comprobar("cece disk: los discos y qué modelos hay en cada uno", c, s, 0, ["▶ 1", "Windows", "NVMe SSD", "2  " + str(otro), "Datos", "hard disk", "grande", "suelto", "cece disk move"])
        c, s = prog(["disk", "datos"], env=env)
        comprobar("elegir disco por su etiqueta", c, s + ajuste(), 0, ["From now on the models go to " + en(), "slow disk", "Still on another disk", "cece disk move all", en()])
        c, s = prog(["models"], env=env)
        comprobar("los del otro disco siguen ahí", c, s, 0, ["✓ grande", "suelto"])
        c, s = prog(["disk", "move", "grande"], env=env)
        n = ins("grande").get("archivo", "")
        igual = pathlib.Path(n).exists() and pathlib.Path(n).read_bytes() == pathlib.Path(modelo).read_bytes()
        comprobar("mover un modelo: igual, apuntado en el catálogo y sin dejar nada atrás", c, s + f"\n{n}\nigual={igual}\noriginal: {hay(m)}\ntrabajo: {len(list(otro.rglob('.*')))}", 0,
                  ["Moved", en("grande", "grande.gguf"), "igual=True", "original: no hay", "trabajo: 0"])
        c, s = prog(["disk", "move", "suelto", "2"], env=env)
        c2, s2 = prog(["bench", "suelto", "--prompt", "16", "--gen", "4", "--rep", "1", "--motor", "llama", "--sin-revisar"], env=env)
        comprobar("mover uno suelto, y se usa desde el otro disco", c or c2, s + s2 + hay(casa / "Modelos" / "suelto.gguf") + " " + hay(en("suelto.gguf")), 0, ["Moved", "no hay hay", "tok/s"])
        c, s = prog(["disk", "auto"], env=env)
        comprobar("disk auto: el de siempre", c, s + "·" + ajuste() + "·", 0, [str(casa / "Modelos"), "··"])
        c, s = prog(["disk", "move", "grande", "1", "--keep"], env=env)
        comprobar("copiar con --keep", c, s + hay(n) + ins("grande").get("archivo", ""), 0, ["Copied", "hay" + str(m)])
        c, s = prog(["uninstall", "grande", "--yes"], env=env)
        comprobar("desinstalar quita las dos copias", c, s + hay(n) + hay(m), 0, ["no hayno hay"])
        # 🔌 El disco se desconecta: se dice, no se baja otra vez ni se desinstala a medias; al volver, todo sigue.
        prog(["disk", "2"], env=env)
        pathlib.Path(en("grande")).mkdir(parents=True)
        shutil.copy(modelo, en("grande", "grande.gguf"))
        prog(["install", en("grande", "grande.gguf")], env=env)
        lejos = otro.with_name(otro.name + "-fuera")
        os.rename(otro, lejos)
        try:
            sin = dict(env, CECE_PRUEBA_DISCOS=f"{casa}|Windows|NVMe SSD")
            c, s = prog(["disk"], env=sin)
            comprobar("disco desconectado: avisa y sigue con el de siempre", c, s, 0, ["isn't connected now", "New models go to " + str(casa / "Modelos")])
            c, s = prog(["models"], env=sin)
            comprobar("disco desconectado: el catálogo lo marca", c, s, 0, ["its disk isn't connected"])
            c, s = prog(["chat", "grande"], env=sin, entrada="hola\n")
            comprobar("disco desconectado: el chat lo dice y no lo baja otra vez", c, s, 1, ["is on a disk that isn't connected now", "Connect it"], ["isn't installed yet", "Hugging Face"])
            c, s = prog(["uninstall", "grande", "--yes"], env=sin)
            comprobar("disco desconectado: no se desinstala a medias", c, s + hay(otro), 1, ["isn't connected", "no hay"])
        finally:
            os.rename(lejos, otro)
        c, s = prog(["models"], env=env)
        comprobar("al volver a conectarlo, todo sigue", c, s, 0, ["✓ grande", "suelto"], ["isn't connected"])
        # Un archivo tuyo, de fuera de las carpetas de Cece: se copia.
        mio = casa / "mio"
        mio.mkdir()
        shutil.copy(modelo, mio / "mio.gguf")
        prog(["install", str(mio / "mio.gguf")], env=env)
        c, s = prog(["disk", "move", "mio", "2"], env=env)
        comprobar("un archivo tuyo se copia y el tuyo se queda", c, s + hay(mio / "mio.gguf") + ins("mio").get("archivo", ""), 0, ["Copied", "hay" + en("mio", "mio.gguf")])
        for que, args, espera in (("un disco que no hay", ["disk", "Z:"], "can't find"), ("un modelo que no hay", ["disk", "move", "nada", "2"], "isn't installed"), ("--disk que no hay", ["models", "--disk", "Q:"], "can't find")):
            c, s = prog(args, env=env)
            comprobar(que, c, s, 1, [espera])
        c, s = prog(["settings", "disk", str(otro / "IA")], env=env)
        comprobar("una carpeta cualquiera", c, s + ajuste(), 0, [str(otro / "IA")])
        c, s = prog(["disk", "--measure"], env=env)
        comprobar("medir los discos (y sin dejar el archivo de prueba)", c, s + f"\nrestos: {len(list(casa.rglob('.cece*'))) + len(list(otro.rglob('.cece*')))} · medidos: {s.count('GB/s')}", 0, ["restos: 0 · medidos: 2"])
        # Ctrl+C a medias: todo como estaba.
        if os.name != "nt" and os.stat(casa).st_dev != os.stat(otro).st_dev and shutil.disk_usage(casa).free > 3 << 30 and shutil.disk_usage(otro).free > 3 << 30:
            g = casa / "Modelos" / "gordo"
            g.mkdir()
            shutil.copy(modelo, g / "gordo.gguf")
            with open(g / "extra.bin", "wb") as f:
                for _ in range(1000):
                    f.write(b"\1" * (1 << 20))
            prog(["models"], env=env)
            pr = subprocess.Popen([PROGRAMA, "disk", "move", "gordo", "2", "--sin-color", "--progreso"], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            t0 = time.time()
            while time.time() - t0 < 20 and pr.poll() is None and not any(x.stat().st_size > 50 << 20 for x in otro.rglob("*.mudanza")):
                time.sleep(0.01)
            pr.send_signal(signal.SIGINT)
            s = pr.communicate(timeout=60)[0].decode("utf-8", "replace")
            comprobar("Ctrl+C a medias: todo sigue donde estaba", pr.returncode, s + f"\nen el otro: {hay(en('gordo'))} · aquí: {len(list(g.iterdir()))}", 1, ["everything is still where it was", "en el otro: no hay · aquí: 2"])
    finally:
        shutil.rmtree(casa, ignore_errors=True)
        shutil.rmtree(otro, ignore_errors=True)


def probar_panel_elegir(modelo):
    """🎮💽 Lo mismo desde el panel, con Cece abierto: vale desde el siguiente mensaje, y el panel responde mientras se abre un modelo."""
    if os.name == "nt":
        return
    import http.client
    casa, otro = pathlib.Path(tempfile.mkdtemp(prefix="cece-elegir-")), otro_disco()
    falso = casa / "magnitude"
    falso.write_text(MAGNITUDE_DE_MENTIRA, encoding="utf-8")
    falso.chmod(0o755)
    with socket.socket() as x:
        x.bind(("127.0.0.1", 0))
        puerto = x.getsockname()[1]
    reg = casa / "arranques.txt"
    env = dict(ENV, CECE_HOME=str(casa / "datos"), CECE_MAGNITUDE=str(falso), CECE_PRUEBA_SIN_SITIO="1", CECE_PRUEBA_GPUS=RTX + ";" + RADEON, CECE_PRUEBA_PARADAS="NVIDIA GeForce GTX 1060|22|0", CECE_SIN_DFLASH="1", MENTIRA_TARDA="3",
               CECE_PRUEBA_DISCOS=f"{casa}|Windows|NVMe SSD;{otro}|Datos|SSD", REGISTRO_MENTIRA=str(reg), NO_PROXY="127.0.0.1", no_proxy="127.0.0.1")
    m = casa / "datos" / "Modelos" / "grande"
    m.mkdir(parents=True)
    shutil.copy(modelo, m / "grande.gguf")
    prog(["install", str(m / "grande.gguf")], env=env)
    prog(["settings", "motor", "magnitude-solo"], env=env)
    log = open(casa / "servir.log", "w+", encoding="utf-8")
    serv = subprocess.Popen([PROGRAMA, "servir", "--port", str(puerto), "--sin-movil", "--sin-color"], env=env, stdout=log, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
    token = ""

    def pedir(ruta, cuerpo=None, timeout=60):
        c = http.client.HTTPConnection("127.0.0.1", puerto, timeout=timeout)
        c.request("POST" if cuerpo is not None else "GET", ruta, json.dumps(cuerpo) if cuerpo is not None else None, {"X-Cece-Token": token, "Content-Type": "application/json"})
        r = c.getresponse()
        t = r.read().decode("utf-8", "replace")
        c.close()
        return r.status, t

    graficas = lambda: " | ".join(x.split()[-1] for x in reg.read_text().splitlines()) if reg.exists() else ""
    decir = lambda: pedir("/api/chat", {"mensaje": "hola", "nivel": "no"})[1]
    try:
        for _ in range(80):
            try:
                token = re.search(r'TOKEN\s*=\s*"([^"]+)"', pedir("/")[1]).group(1)
                break
            except OSError:
                time.sleep(0.25)
        # ⏳ Mientras se abre un modelo (con Cece Gigant Model Motor, minutos), el panel tiene que seguir vivo aunque pregunte cada segundo.
        h = threading.Thread(target=decir)
        h.start()
        time.sleep(0.8)
        t0 = time.time()
        vs = [pedir("/api/estado", timeout=10)[1] for _ in range(3)]
        tardo = time.time() - t0
        h.join()
        comprobar("panel: responde mientras se abre un modelo, y dice cuál", 0, f"rápido={tardo < 1.5} ({tardo:.2f} s) " + json.dumps(json.loads(vs[-1]).get("cargando"), ensure_ascii=False), 0, ["rápido=True", '"id": "grande"'])
        comprobar("panel: el estado de después ya no lo dice", 0, json.dumps(json.loads(pedir("/api/estado")[1]).get("cargando")) + " " + graficas(), 0, ["null vulkan:aa"])
        c, s = pedir("/api/graficas")
        comprobar("panel: las gráficas", 0 if c == 200 else c, s, 0, ['"usa":"NVIDIA GeForce RTX 5060 Laptop GPU"', '"nombre":"AMD Radeon 780M Graphics"', '"a_mano":false'])
        comprobar("panel: la que no va, con su motivo", 0, s + json.dumps(json.loads(pedir("/api/estado")[1])["equipo"]["paradas"]), 0,
                  ['"nombre":"NVIDIA GeForce GTX 1060","por_que":"it\'s disabled in Windows', '"nombre": "NVIDIA GeForce GTX 1060"', '"avisar": true'])
        c, s = pedir("/api/graficas", {"elegir": "0,1"})
        reg.write_text("")
        ev = decir()
        comprobar("panel: elegir las dos vale desde el siguiente mensaje, sin reiniciar", 0 if c == 200 else c, s + ev[-600:] + "\n· " + graficas(), 0, ['"a_mano":true', "y responde", "· vulkan:aa,vulkan:bb"])
        c, s = pedir("/api/config", {"clave": "gpu", "valor": "1"})
        reg.write_text("")
        ev = decir()
        comprobar("panel: y cambiar a la otra", 0 if c == 200 else c, s + ev[-600:] + "\n· " + graficas(), 0, ["y responde", "· vulkan:bb"])
        reg.write_text("")
        ev = decir()
        comprobar("panel: sin cambios no se vuelve a abrir", 0, ev[-600:] + "\n· " + graficas() + "·", 0, ["y responde", "· ·"])
        # 👋 Con «xmax», un «hola» para empezar se contesta ya (un modelo grande pensaba minutos antes de saludar); lo demás, con lo que elegiste.
        di = lambda t: "".join(j["texto"] for j in (json.loads(x[6:]) for x in pedir("/api/chat", {"mensaje": t, "nivel": "xmax"})[1].splitlines() if x.startswith("data: {")) if j.get("tipo") == "texto")
        for t in ("hola", "¡Hola, Cece! ¿Qué tal?", "Buenos días"):
            comprobar(f"panel: «{t}» se contesta sin razonar aunque esté en xmax", 0, di(t), 0, ["none", "y responde"])
        for t in ("hola, hazme una web", "¿cuánto es 2+2?"):
            comprobar(f"panel: «{t}» sí razona en xmax", 0, di(t), 0, ["esfuerzo", "y responde"], no_espera=["none"])
        c, s = pedir("/api/graficas", {"elegir": "rtx 9090"})
        comprobar("panel: una que no hay", c, s, 400, ["I can't see"])
        # 💽
        c, s = pedir("/api/discos")
        comprobar("panel: los discos", 0 if c == 200 else c, s, 0, ['"nombre":"Datos"', '"tipo":"NVMe SSD"', '"id":"grande"', '"elegido":true'])
        c, s = pedir("/api/discos", {"elegir": str(otro)})
        comprobar("panel: elegir otro disco", 0 if c == 200 else c, s, 0, [str(otro / "cece-local-ai" / "Modelos").replace("\\", "\\\\")])
        c, s = pedir("/api/modelos/mover", {"id": "grande", "disco": str(otro)})
        t0 = time.time()
        while time.time() - t0 < 30 and '"en marcha"' in pedir("/api/descargas")[1]:
            time.sleep(0.2)
        d = pedir("/api/descargas")[1]
        nuevo = otro / "cece-local-ai" / "Modelos" / "grande" / "grande.gguf"
        reg.write_text("")
        ev = decir()
        comprobar("panel: mover un modelo abierto (se cierra, se mueve y se vuelve a abrir desde el otro disco)", 0 if c == 200 else c, s + d + f" nuevo={nuevo.exists()} viejo={m.exists()}" + ev[-600:] + "· " + graficas(), 0,
                  ['"estado":"hecha"', "Moved", "nuevo=True viejo=False", "y responde", "· vulkan:bb"])
        c, s = pedir("/api/modelos")
        comprobar("panel: el catálogo dice en qué disco está", 0 if c == 200 else c, s[-20000:], 0, ['"disco":"' + str(otro), '"falta":""'])
        c, s = pedir("/api/modelos/mover", {"id": "nada", "disco": str(otro)})
        comprobar("panel: mover uno que no hay", c, s, 400, ["isn't installed"])
    except Exception as e:
        log.flush()
        comprobar("panel: elegir gráfica y disco", 1, f"{e!r}\n" + (casa / "servir.log").read_text(encoding="utf-8")[-3000:], 0)
    finally:
        serv.terminate()
        try:
            serv.wait(timeout=30)
        except subprocess.TimeoutExpired:
            serv.kill()
        log.close()
        shutil.rmtree(casa, ignore_errors=True)
        shutil.rmtree(otro, ignore_errors=True)


def probar_no_cabe(modelo):
    """🌋 Un modelo que no cabe en la gráfica y la RAM: Cece Gigant Model Motor va quitando cosas hasta que cabe, y responde.  Con un
    Cece Gigant Model Motor de mentira que dice cuánta memoria le falta (como el de verdad) y no admite el razonamiento «medium» (como Qwen4)."""
    if os.name == "nt":
        return
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-nocabe-"))
    (casa / "m").mkdir()
    shutil.copy(modelo, casa / "m" / "grande.gguf")
    shutil.copy(modelo, casa / "m" / "mmproj-F16.gguf")
    __import__("borrador_prueba").hacer(modelo, casa / "m" / "dflash-grande.gguf", capas=(1, 2))
    falso = casa / "magnitude"
    falso.write_text(MAGNITUDE_DE_MENTIRA, encoding="utf-8")
    falso.chmod(0o755)
    reg = casa / "arranques.txt"
    env = dict(ENV, CECE_HOME=str(casa / "datos"), CECE_MAGNITUDE=str(falso), CECE_PRUEBA_GPU="1", CECE_PRUEBA_SIN_SITIO="1",
               REGISTRO_MENTIRA=str(reg), NO_PROXY="127.0.0.1", no_proxy="127.0.0.1")
    orden = ["chat", str(casa / "m" / "grande.gguf"), "--pensar", "medio", "--sin-revisar", "--max", "24"]
    try:
        c, s = prog(orden, env=env, entrada="hola\n", timeout=300)
        comprobar("no cabe: Cece Gigant Model Motor quita cosas hasta que cabe y responde", c, s + "\n· arranques: " + " | ".join(reg.read_text().split("\n")), 0,
                  ["Cece Gigant Model Motor mode", "without speculative decoding or vision", "esfuerzo high y responde",
                   "arranques: vision auto 2048 auto | sin plain 2048 auto"])
        reg.write_text("")
        c, s = prog(orden, env=env, entrada="hola\n", timeout=300)
        comprobar("no cabe: la segunda vez va directo a lo que funcionó", c, s + "\n· arranques: " + " | ".join(reg.read_text().split("\n")), 0,
                  ["y responde", "arranques: sin plain 2048 auto"], no_espera=["didn't start like that"])
        # 🪜 Con más memoria libre que aquella vez se prueba otra vez con más, pero lo que se sabe que no cabe no se repite (cada intento
        # son minutos con un modelo grande: «hola» tardó 16 en contestarse).
        nota = casa / "datos" / "perfiles" / "grande.magnitude.json"
        def otra_vez(**cambios):
            j = json.loads(nota.read_text())
            j.update(cambios)
            nota.write_text(json.dumps(j))
            reg.write_text("")
            c, s = prog(orden, env=env, entrada="hola\n", timeout=300)
            return c, s + "\n· arranques: " + " | ".join(reg.read_text().split("\n"))
        mucho = {k: dict(v, pide=1 << 60) for k, v in json.loads(nota.read_text())["no_cupo"].items()}
        poco = {k: dict(v, pide=1) for k, v in mucho.items()}
        c, s = otra_vez(libre=1, no_cupo=mucho)
        comprobar("no cabe: con algo más de memoria, lo que aún no cabe no se vuelve a intentar", c, s, 0, ["y responde", "arranques: sin auto 2048 auto | sin plain 2048 auto"],
                  no_espera=["vision auto"])
        c, s = otra_vez(libre=1, no_cupo=poco)
        comprobar("no cabe: con memoria de sobra sí se prueba con todo", c, s, 0, ["y responde", "arranques: vision auto 2048 auto | sin plain 2048 auto"])
        j = json.loads(nota.read_text())
        c, s = otra_vez(a_medias=True, no_cupo={k: dict(v, pide=1 << 60) for k, v in j["no_cupo"].items()})
        comprobar("no cabe: si se cortó a mitad, sigue por donde iba", c, s, 0, ["y responde"], no_espera=["vision auto"])
        # Lo que tiene que ir en la gráfica no cabe en ella: Cece Gigant Model Motor ni lo intenta (tardaba minutos en cinco intentos).
        reg.write_text("")
        c, s = prog(orden, env=dict(env, CECE_PRUEBA_GPU="2"), entrada="hola\n", timeout=300)
        comprobar("lo fijo no cabe en la gráfica: directo a otro motor, sin intentos", c, s + f"\n· arranques: {len(reg.read_text())}", 0,
                  ["in the graphics card for this model", "another engine splits it", "tok/s", "arranques: 0"], no_espera=["didn't start", "Cece Gigant Model Motor couldn't"])
        reg.write_text("")
        c, s = prog(orden + ["--gpu", "both"], env=dict(env, CECE_PRUEBA_GPU="2", CECE_PRUEBA_GPUS=RTX + ";" + RADEON), entrada="hola\n", timeout=300)
        comprobar("ni entre las dos: cuánta RAM hay que liberar", c, s + f"\n· arranques: {len(reg.read_text())}", 0,
                  ["in the graphics cards for this model", "the AMD Radeon 780M Graphics uses the RAM: close other programs to free", "another engine splits it", "arranques: 0"],
                  no_espera=["didn't start", "To share it"])
        # Lo que un motor no sabe leer del modelo: se dice una vez, sin intentos de más, y no se repite al abrirlo otra vez.
        notas = casa / "datos" / "perfiles"
        olvidar = lambda: [f.unlink() for f in notas.glob("*magnitude*.json")]
        olvidar()
        reg.write_text("")
        c, s = prog(orden, env=dict(env, MENTIRA_RARO="pesos"), entrada="hola\n", timeout=300)
        uno = [x for x in reg.read_text().split("\n") if x]
        c2, s2 = prog(orden, env=dict(env, MENTIRA_RARO="pesos"), entrada="hola\n", timeout=300)
        dos = [x for x in reg.read_text().split("\n") if x]
        comprobar("un modelo que Cece Gigant Model Motor no sabe leer: un intento, otro motor, y no se repite", c or c2, s + s2 + f"\n· arranques: {len(uno)} y {len(dos)}", 0,
                  ["Cece Gigant Model Motor couldn't load the model: weight", "going on with another engine", "(Cece Gigant Model Motor can't run this model yet: weight", "tok/s", "arranques: 1 y 1"],
                  no_espera=["with the CPU only"])
        comprobar("un modelo que Cece Gigant Model Motor no sabe leer: la segunda vez, sin error", 0, s2, 0, ["tok/s"], no_espera=["couldn't load the model", "didn't start"])
        olvidar()
        reg.write_text("")
        c, s = prog(orden, env=dict(env, MENTIRA_RARO="vision", MENTIRA_VE="1"), entrada="hola\n", timeout=300)
        c2, s2 = prog(orden, env=dict(env, MENTIRA_RARO="vision", MENTIRA_VE="1"), entrada="hola\n", timeout=300)
        comprobar("si solo falla la visión del modelo, se abre sin ella (y la próxima vez, directo)", c or c2, s + "\n=== 2.ª\n" + s2, 0,
                  ["can't use this model's vision", "y responde"], no_espera=["going on with another engine"])
        comprobar("si solo falla la visión: la segunda vez no se prueba", 0, s2, 0, ["y responde"], no_espera=["can't use this model's vision"])
    finally:
        shutil.rmtree(casa, ignore_errors=True)


def probar_dflash(modelo):
    """⚡ DFlash-2: se baja solo con el modelo, solo si es el suyo, y si nadie lo publicó se dice y ya está.  Con un Hugging Face
    de mentira y borradores diminutos.  Devuelve la carpeta de Cece para probarlo con los motores."""
    import borrador_prueba, urllib.parse
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-dflash-"))
    hf = casa / "hf"
    repos = {"yo/Prueba-GGUF": {}, "otro/Prueba-Uncensored-DFlash2-GGUF": {}, "bueno/Prueba-DFlash2-GGUF": {}, "malo/Prueba-DFlash-GGUF": {}, "yo/Junto-GGUF": {}, "yo/Sin-GGUF": {}}
    def poner(repo, nombre, hacer):
        (hf / repo).mkdir(parents=True, exist_ok=True)
        hacer(hf / repo / nombre)
        repos[repo][nombre] = (hf / repo / nombre).stat().st_size
    copia = lambda f: shutil.copy(modelo, f)
    for r in ("yo/Prueba-GGUF", "yo/Junto-GGUF", "yo/Sin-GGUF"): poner(r, r[3:-5] + "-F16.gguf", copia)
    bien = lambda f: borrador_prueba.hacer(modelo, f)
    poner("otro/Prueba-Uncensored-DFlash2-GGUF", "x-DFlash2-Q4_K_M.gguf", bien)
    poner("malo/Prueba-DFlash-GGUF", "Prueba-DFlash-Q4_K_M.gguf", bien)
    poner("bueno/Prueba-DFlash2-GGUF", "Prueba-DFlash2-BF16.gguf", bien)
    poner("bueno/Prueba-DFlash2-GGUF", "Prueba-DFlash2-Q4_K_M.gguf", lambda f: borrador_prueba.hacer(modelo, f, vocabulario=False))  # (como el de Muse Glimmer)
    poner("yo/Junto-GGUF", "dflash-Junto-Q8_0.gguf", lambda f: borrador_prueba.hacer(modelo, f, ancho=128))  # (no es el suyo)
    pedidos = []

    class H(http.server.SimpleHTTPRequestHandler):
        def log_message(self, *a): pass
        def do_GET(self):
            u = urllib.parse.urlparse(self.path)
            pedidos.append(urllib.parse.unquote(self.path))
            if u.path == "/api/models":
                q = urllib.parse.parse_qs(u.query)["search"][0].lower()
                junto = lambda s: "".join(c for c in s.lower() if c.isalnum())
                d = [{"id": r, "downloads": 9000 if r.startswith("otro") else 10} for r in repos if junto(q) in junto(r)]
            elif u.path.startswith("/api/models/"):
                r = urllib.parse.unquote(u.path[12:])
                if r not in repos: return self.send_error(404)
                d = {"siblings": [{"rfilename": n, "size": t} for n, t in repos[r].items()]}
            else:
                self.path = urllib.parse.unquote(u.path).replace("/resolve/main", "")
                return super().do_GET()
            d = json.dumps(d).encode()
            self.send_response(200); self.send_header("Content-Length", str(len(d))); self.end_headers(); self.wfile.write(d)

    web = http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(H, directory=str(hf)))
    threading.Thread(target=web.serve_forever, daemon=True).start()
    env = dict(ENV, CECE_HOME=str(casa / "datos"), HF_ENDPOINT=f"http://127.0.0.1:{web.server_address[1]}", NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", CECE_PRUEBA_SIN_ESPERA="1")
    env.pop("CECE_SIN_DFLASH", None)
    c, s = prog(["instalar", "hf:yo/Prueba-GGUF", "--si"], env=env, timeout=300)
    hay = sorted(x.name for x in (casa / "datos").rglob("*DFlash*.gguf"))
    comprobar("dflash: con el modelo se baja su DFlash-2 (el Q4 del repo bueno, no el de una variante)", c, s + f"\n{hay}", 0,
              ["Prueba-DFlash2-Q4_K_M.gguf", "Drafter ready", "['Prueba-DFlash2-Q4_K_M.gguf']"], ["Uncensored"])
    c, s = prog(["instalar", "hf:yo/Junto-GGUF", "--si"], env=env, timeout=300)
    hay = sorted(x.name for x in (casa / "datos").rglob("*Junto*.gguf"))
    comprobar("dflash: uno que no es de este modelo no se queda", c, s + f"\n{hay}", 0, ["it's for a model of width 128", "['Junto-F16.gguf']", "Installed."])
    c, s = prog(["instalar", "hf:yo/Sin-GGUF", "--si"], env=env, timeout=300)
    c2, s2 = prog(["dflash", "sin-gguf"], env=env, timeout=120)
    comprobar("dflash: si nadie lo publicó, lo dice y el modelo funciona igual", c, s + s2 + f"\norden: {c2}", 0, ["No DFlash drafter: nobody has published", "Installed.", "orden: 1"])
    # Un modelo ya instalado sin su borrador: se baja al abrirlo (una vez) y se usa.  El texto es el mismo que sin él.
    if pathlib.Path(PROGRAMA).with_name("cece-ik-servidor" + (".exe" if os.name == "nt" else "")).is_file():
        for f in (casa / "datos").rglob("Prueba-DFlash2-Q4_K_M.gguf"): f.unlink()
        orden = [PROGRAMA, "chat", "prueba-gguf", "--motor", "ik", "--magnitude", "no", "--max", "60", "--temp", "0", "--sin-revisar", "--sin-plugins", "--sin-memoria", "--sin-color"]
        c, s = correr(orden, entrada="hola\n", timeout=300, env=env)
        antes = len(pedidos)
        c2, s2 = correr(orden, entrada="hola\n", timeout=300, env=env)
        c3, s3 = correr(orden + ["--sin-especulativa"], entrada="hola\n", timeout=300, env=env)
        quedo = lambda t: [x for x in t.split("AI ›", 1)[-1].split("\n") if x.strip()][:1]
        comprobar("dflash: ik_llama.cpp lo baja al abrir, lo usa y escribe el mismo texto", c or c2 or c3,
                  s + s2 + f"\nigual: {quedo(s) == quedo(s2) == quedo(s3) != []} · pedidos después: {len(pedidos) - antes}", 0,
                  ["Prueba-DFlash2-Q4_K_M.gguf", "speculative DFlash-2", "igual: True", "pedidos después: 0"], [] if sys.platform == "darwin" else ["without DFlash"])
        # Uno que el motor no sabe usar: se sigue sin él, no se queda el modelo sin abrir.
        for f in (casa / "datos").rglob("Prueba-DFlash2-Q4_K_M.gguf"):
            f.write_bytes(f.read_bytes().replace(b"blk.0.attn_q_norm.weight", b"blk.0.attn_q_nada.weight"))
        c, s = correr(orden, entrada="hola\n", timeout=300, env=env)
        comprobar("dflash: si el borrador no vale, se abre sin él", c, s, 0, ["trying without DFlash", "ik_llama.cpp", "tok/s"], ["going on with llama.cpp"])
        c, s = correr(orden, entrada="hola\n", timeout=300, env=env)
        comprobar("dflash: y la próxima vez ni se intenta (la culpa es del borrador, no del modelo)", c, s, 0, ["ik_llama.cpp", "tok/s"], ["trying without DFlash", "can't run this model", "speculative DFlash"])
    web.shutdown()
    shutil.rmtree(casa, ignore_errors=True)


def probar_voz():
    """🎤 La voz: bajarla (de un Hugging Face de mentira), escuchar, hablar y el panel, con dos modelos de juguete con la forma de los de verdad."""
    import http.client
    sys.path.insert(0, str(pathlib.Path(__file__).parent))
    import voz_prueba
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-voz-"))
    voz_prueba.hacer(casa / "hf")
    voz_prueba.hacer_habla(casa / "hf")
    for n, seg, v in (("habla", 1.5, 6000), ("nada", 1.5, 0), ("larga", 70, 6000)): voz_prueba.sonido(casa / (n + ".wav"), seg, v)
    (casa / "roto.wav").write_bytes(b"esto no es un sonido" * 20)

    class H(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def do_GET(self):
            p = urllib.parse.unquote(self.path).split("?")[0].strip("/").split("/")
            suyos = [x for x in (casa / "hf").iterdir() if x.name.replace("mmproj-", "").startswith(p[-1][:6] if p[0] == "api" else "") and (p[0] != "api" or p[3][:6] in x.name)]
            if p[0] == "api": d = json.dumps({"siblings": [{"rfilename": x.name, "size": x.stat().st_size} for x in suyos]}).encode()
            else: d = (casa / "hf" / p[-1]).read_bytes() if (casa / "hf" / p[-1]).exists() else None
            if d is None: return self.send_error(404)
            self.send_response(200); self.send_header("Content-Length", str(len(d))); self.end_headers(); self.wfile.write(d)

    web = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=web.serve_forever, daemon=True).start()
    ia = ModeloGuion()
    with socket.socket() as x:
        x.bind(("127.0.0.1", 0)); p_api = x.getsockname()[1]
    env = dict(ENV, CECE_HOME=str(casa / "d"), HF_ENDPOINT=f"http://127.0.0.1:{web.server_address[1]}", NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", CECE_PRUEBA_SIN_ESPERA="1",
               OPENAI_API_KEY="clave-de-prueba", OPENAI_BASE_URL=ia.url)
    def orden(*a):
        c, x = correr([PROGRAMA, "voice", *a, "--sin-color"], timeout=120, env=env)
        return c, x.replace("\r\n", "\n")  # (en Windows las líneas acaban en \r\n)
    srv = None
    try:
        # 🗣 Del español escrito a los sonidos (la referencia es espeak-ng, con el que aprendió la voz).
        sonidos = lambda t: orden("say", t, "--sounds")[1]
        juntas = "\n".join(sonidos(t) for t in (
            "El gobierno anunció nuevas medidas para la vivienda en Zaragoza.", "¿Qué hora es? Son las 10:30, y quedan 3 minutos.", "El 25/12/2026 cuesta 1.234,50 € con un 21% de IVA.",
            "La guitarra del pingüino, la cigüeña y un gato en Berlín.", "**Hecho:** mira `src/voz.hpp` y [la página](https://ejemplo.com/x?y=1).", "Sure, I can do that for you.", "Je suis content de vous voir."))
        comprobar("voz: el español escrito, en sus sonidos (números, horas, fechas, siglas, sin el Markdown)", 0, juntas, 0,
                  ["el ɣoβjˈeɾno ˌanunθjˈo nwˈeβas meðˈiðas pˌaɾa la βiβjˈɛnda en θˌaɾaɣˈoθa", "diez y media", "veinticinco de diciembre de dos mil veintiséis", "mil doscientos treinta y cuatro coma cincuenta euros",
                   "la ɣitˈara ðel piŋɡwˈino", "θiɣwˈeɲa", "ˈuŋ ɡˈato", "em beɾlˈin", "la pˈaxina", "\nen\n"], ["**", "`", "ejemplo.com/x", "1.234"])
        c, s = orden()
        c2, s2 = orden("listen", str(casa / "habla.wav"))
        comprobar("voz: sin instalar lo dice", c, s + s2 + f"\n{c2}", 0, ["not installed", "1.3 GB", "cece voice install", "\n1"], ["¡Hola"])
        c, s = orden("install")
        c2, s2 = orden("install")
        comprobar("voz: se baja de sus repos oficiales, una vez", c or c2, s + s2, 0, ["Voice installed", "Qwen3-ASR-0.6B-Q8_0.gguf", "mmproj-Kokoro-82M-F16.gguf", "already installed"], ["✗"])
        r = [orden("listen", str(casa / (n + ".wav"))) for n in ("habla", "nada", "larga", "roto")]
        comprobar("voz: escucha (también un audio largo, a trozos), el silencio no se lo inventa y lo que no es sonido lo dice", r[0][0] or r[1][0] or r[2][0], "\n".join(x[1] for x in r) + f"\ncódigo {r[3][0]}", 0,
                  ["¡Hola Cece!\n🎤 1.5 s", "· Spanish", "(nobody speaks)", "¡Hola Cece! ¡Hola Cece! ¡Hola Cece!", "isn't a sound I can read", "código 1"])
        wav = casa / "di.wav"
        c, s = orden("say", "Hola, soy Cece.", "--file", str(wav))
        c2, s2 = orden("say", "Hola, soy Cece.", "--voice", "man", "--file", str(casa / "di2.wav"))
        c3, s3 = orden("say", "Je suis content de vous voir dans la maison.", "--file", str(casa / "no.wav"))
        import wave
        with wave.open(str(wav)) as w: dura = w.getnframes() / w.getframerate(); hz = w.getframerate()
        comprobar("voz: habla, con voz de mujer o de hombre, y no lee otros idiomas como si fueran español", c or c2, f"{s}{s2}{s3}\n{hz} Hz, {dura:.1f} s, {c3} {(casa / 'no.wav').exists()}", 0,
                  ["ef_dora", "em_alex", "24000 Hz", "only speaks Spanish and English", "1 False"], ["0.0 s\n"])
        # 🌐 Lo que usa el panel.
        srv = subprocess.Popen([PROGRAMA, "serve", "openai:m", "--port", str(p_api), "--sin-movil", "--sin-color"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        token = [""]

        def pedir(metodo, ruta, cuerpo=None, tipo="application/json", clave=True):
            h = http.client.HTTPConnection("127.0.0.1", p_api, timeout=120)
            try:
                h.request(metodo, ruta, cuerpo if isinstance(cuerpo, bytes) else json.dumps(cuerpo) if cuerpo is not None else None, {"Content-Type": tipo, **({"X-Cece-Token": token[0]} if clave else {})})
                r = h.getresponse()
                return r.status, r.read(), r.getheader("Content-Type")
            except OSError as e: return 0, str(e).encode(), ""
            finally: h.close()

        for _ in range(120):
            if pedir("GET", "/health")[0] == 200: break
            time.sleep(0.5)
        token[0] = re.search(rb'const TOKEN = "([^"]+)"', pedir("GET", "/")[1])[1].decode()
        audio = (casa / "habla.wav").read_bytes()
        hay = pedir("GET", "/api/voz")
        pre = pedir("POST", "/api/voz/calentar", {"decir": True})
        o = pedir("POST", "/api/voz/escuchar", audio, "application/octet-stream")
        d = pedir("POST", "/api/voz/decir", {"texto": "Hola.", "voz": "hombre"})
        otras = [pedir("POST", "/api/voz/escuchar", audio, "application/octet-stream", clave=False)[0], pedir("POST", "/api/voz/escuchar", audio, "text/plain")[0], pedir("POST", "/api/voz/decir", {"texto": ""})[0],
                 pedir("POST", "/api/voz/decir", {"texto": "Je suis content de vous voir dans la maison"})[0], pedir("POST", "/api/voz/decir", {"texto": "```\ncódigo\n```"})[0], pedir("POST", "/api/voz/decir", {"texto": "hola", "voz": "../x"})[0]]
        comprobar("voz: el panel escucha y habla, solo con su clave", 0, f"{hay[1].decode()} {pre[0]} {o[0]} {o[1].decode()} {d[0]} {d[2]} {d[1][:4]} {otras}", 0,
                  ['"oir":true', '"decir":true', "200 200", '"texto":"¡Hola Cece!"', "200 audio/wav b'RIFF'", "[403, 415, 400, 409, 204, 400]"])
        ia.guion = ["Son las tres."]
        cuerpo = {"mensaje": "¿Qué hora es en Zaragoza?", "modelo": "openai:m", "modo": "chat", "web": False, "memoria": False, "voz": True}
        t = pedir("POST", "/api/chat", cuerpo)[1].decode()
        cid = re.search(r'"tipo": ?"inicio"', t) and json.loads(next(l[6:] for l in t.splitlines() if '"inicio"' in l))["chat"]
        guardado = pedir("GET", "/api/chats/" + str(cid))[1].decode()
        comprobar("voz: al modelo se le dice que le hablan, y en la conversación queda solo lo que dijiste", 0, json.dumps(ia.vistas[-1]["messages"], ensure_ascii=False) + "\n---\n" + guardado, 0,
                  ["said this out loud", '"texto":"¿Qué hora es en Zaragoza?"', "Son las tres."])
        comprobar("voz: (y no queda el aviso)", 0, guardado, 0, ["Zaragoza"], ["out loud"])
    finally:
        if srv:
            srv.terminate()
            try: srv.wait(30)
            except subprocess.TimeoutExpired: srv.kill()
        ia.web.shutdown(); web.shutdown()
        shutil.rmtree(casa, ignore_errors=True)


def probar_enlaces(modelo):
    """🔗 «cece instalar gguf: ENLACE»: la página de un repo, una carpeta, una rama o un archivo, tal como se pega, con un
    Hugging Face de mentira.  El repo imita a uno de verdad: LoRA suelto, un modelo repetido en una carpeta y nombres casi iguales."""
    import http.client, http.server, urllib.parse
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-enlaces-"))
    dato = pathlib.Path(modelo).read_bytes()
    n = "Prueba-1214-GSQ-RCO-"
    repos = {("Alguien/Prueba-1214-GSQ-RCO-GGUF", "main"): {n + "IQ2_XS.gguf": dato, n + "IQ2_XS-Engram-Q2_K.gguf": dato + b"0" * 64, n + "Q2_K-Fast.gguf": dato + b"0" * 128,
                 "Q2_K-Fast/" + n + "Q2_K-Fast.gguf": dato + b"0" * 128, "Q8/" + n + "Q8_0.gguf": dato + b"0" * 256, "lora/Prueba-LoRA.gguf": b"GGUF", "README.md": b"x"},
             ("Alguien/Prueba-1214-GSQ-RCO-GGUF", "v2"): {"Rama-Q4_K_M.gguf": dato},
             ("Otro/Prueba-1214-GSQ-RCO-GGUF", "main"): {"Otro-Q4_K_M.gguf": dato},
             ("Alguien/Sin", "main"): {"model.safetensors": b"x"}}
    # 🧭 Como los de verdad: el original no trae GGUF, y Hugging Face dice qué repos son versiones suyas («base_model:quantized:…»).
    cuanto, de = {}, {}  # tamaños de mentira · las etiquetas de cada repo
    def cabecera(tabla, pesos):  # un GGUF sin sus datos: una tabla (se lee del disco) y lo demás, y 5 MB de vocabulario
        t = lambda x: struct.pack("<Q", len(x)) + x
        r = b"GGUF" + struct.pack("<IQQ", 3, 2, 2) + t(b"general.architecture") + struct.pack("<I", 8) + t(b"llama") + t(b"x.relleno") + struct.pack("<I", 8) + t(b"v" * 5_000_000)
        lugar = 0
        for nombre, tam in ((b"per_layer_token_embd.weight", tabla), (b"token_embd.weight", pesos)):
            r += t(nombre) + struct.pack("<IQQIQ", 2, 1000, tam // 4000, 0, lugar)
            lugar += tam
        return r + b"\0" * 64
    repos[("Autor/Modelo-9B", "main")] = {"model-00001-of-00002.safetensors": b"x", "model-00002-of-00002.safetensors": b"x", "README.md": b"x"}
    cuanto["Autor/Modelo-9B"] = {"model-00001-of-00002.safetensors": 9 * 10**9, "model-00002-of-00002.safetensors": 9 * 10**9}
    for r_, q_ in (("Autor/Modelo-9B-GGUF", "Q4_K_M"), ("unsloth/Modelo-9B-GGUF", "Q5_K_M"), ("Otro/Modelo-9B-GGUF", "Q8_0"), ("Alguien/Suelto-9B-GGUF", "Q4_0"), ("Otro/Sin-9B-GGUF", "Q8_0")):
        repos[(r_, "main")] = {f"{r_.split('/')[1][:-5]}-{q_}.gguf": dato, "mmproj-BF16.gguf": b"GGUF"}
    de.update({"Autor/Modelo-9B": ["safetensors", "base_model:finetune:Qwen/Base"], "Autor/Modelo-9B-GGUF": ["gguf", "base_model:quantized:Autor/Modelo-9B"], "unsloth/Modelo-9B-GGUF": ["gguf", "base_model:quantized:Autor/Modelo-9B"],
               "Otro/Modelo-9B-GGUF": ["gguf", "base_model:quantized:Otro/Modelo-9B"], "Otro/Sin-9B-GGUF": ["gguf", "base_model:quantized:Otro/Sin-9B"], "Alguien/Suelto-9B-GGUF": ["gguf"],
               "Mlx/Modelo-9B-4bit": ["mlx", "base_model:quantized:Autor/Modelo-9B"], "Autor/Un-Lora": ["base_model:adapter:Autor/Modelo-9B"], "Autor/Tabla-GGUF": ["gguf", "base_model:quantized:Autor/Tabla"]})
    for r_ in ("Mlx/Modelo-9B-4bit", "Autor/Un-Lora", "Autor/Suelto-9B", "Autor/Sin-9B", "Autor/Tabla"): repos[(r_, "main")] = {"model.safetensors": b"x"}
    tamanos = {"Q2_K": 10, "Q4_K_M": 14, "Q6_K": 24, "Q8_0": 40, "BF16": 70}
    repos[("Autor/Tabla-GGUF", "main")] = {f"Tabla-{k}.gguf": cabecera(9 * 10**9, v * 10**9 - 9 * 10**9) for k, v in tamanos.items()}
    cuanto["Autor/Tabla-GGUF"] = {f"Tabla-{k}.gguf": v * 10**9 for k, v in tamanos.items()}
    pedidos, servido = [], [0]

    class H(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def do_GET(self):
            p = urllib.parse.unquote(urllib.parse.urlparse(self.path).path).strip("/").split("/")
            pedidos.append("/".join(p))
            d = None
            q = urllib.parse.parse_qs(urllib.parse.urlparse(self.path).query)
            if p == ["api", "models"]:
                f = [x for x in q.get("filter", []) if x != "gguf"]
                s = "".join(q.get("search", [])).lower()
                d = json.dumps([{"id": k, "downloads": 9000 if k.startswith("unsloth") else 50, "tags": t} for k, t in de.items()
                                if "gguf" in t and all(x in t for x in f) and (f or s in k.lower())]).encode()
            elif p[:2] == ["api", "models"]:
                r = repos.get(("/".join(p[2:4]), p[5] if len(p) > 5 else "main"))
                yo = "/".join(p[2:4])
                if r: d = json.dumps({"id": yo, "tags": de.get(yo, []), "siblings": [{"rfilename": k, "size": cuanto.get(yo, {}).get(k, len(v))} for k, v in r.items()]}).encode()
            elif len(p) > 4 and p[2] == "resolve": d = repos.get(("/".join(p[:2]), p[3]), {}).get("/".join(p[4:]))
            elif p[0] == "web": d = dato
            if d is None: return self.send_error(404)
            if m := re.match(r"bytes=(\d+)-(\d+)$", self.headers.get("Range", "")):  # (solo un trozo: la cabecera)
                d = d[int(m[1]):int(m[2]) + 1]
                servido[0] += len(d)
                self.send_response(206)
            else: self.send_response(200)
            self.send_header("Content-Length", str(len(d))); self.end_headers(); self.wfile.write(d)

    web = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=web.serve_forever, daemon=True).start()
    base = f"http://127.0.0.1:{web.server_address[1]}"
    repo = f"{base}/Alguien/Prueba-1214-GSQ-RCO-GGUF"
    vez = [0]

    def instalar(trozos, entrada=None, misma=False, orden="instalar", si=True, mas={}):
        vez[0] += 0 if misma else 1
        env = dict(ENV, CECE_HOME=str(casa / f"d{vez[0]}"), HF_ENDPOINT=base, NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", CECE_PRUEBA_SIN_ESPERA="1", CECE_SIN_DFLASH="1", **mas)
        c, s = correr([PROGRAMA, orden, *trozos, *(["--si"] if si else []), "--sin-color"], entrada=entrada, timeout=120, env=env)
        return c, s + "\nhay: " + str(sorted(x.relative_to(casa / f"d{vez[0]}").as_posix().split("/", 1)[-1] for x in (casa / f"d{vez[0]}").rglob("*.gguf")))

    try:
        titulo = "[Alguien/Prueba-1214-GSQ-RCO-GGUF at main]"
        for que, t, e in (("pegado tal cual, en Markdown", ["gguf:", f"({titulo}({repo}/tree/main))"], None),
                          ("en Markdown, en trozos sin comillas", ["gguf:", *f"{titulo}({repo}/tree/main)".split(" ")], None),
                          ("la página del repo", ["gguf:", repo + "/tree/main"], None),
                          ("todo junto y con ?…", [f"gguf:{repo}?library=llama.cpp&x=1#files"], None),
                          ("«gguf:» a secas pregunta el enlace", ["gguf:"], f"{titulo}({repo}/tree/main)\n")):
            c, s = instalar(t, e)
            comprobar(f"enlace: {que}", c, s, 0, ["· Q8_0 (", "Installed.", "Q8_0.gguf'"], ["LoRA", "✗"])
        c, s = instalar(["gguf:", f"{repo}/blob/main/{n}IQ2_XS.gguf"])
        comprobar("enlace: a un archivo, ese archivo", c, s, 0, ["· IQ2_XS (", "Installed.", f"{n}IQ2_XS.gguf'"], ["Engram", "Fast"])
        c, s = instalar(["gguf:", f"{repo}?show_file_info={n}IQ2_XS-Engram-Q2_K.gguf"], misma=True, orden="install")
        comprobar("enlace: el que sale al pulsar un archivo; otra versión del mismo repo", c, s, 0, ["· IQ2_XS-ENGRAM-Q2_K (", "Installed."], ["already installed"])
        c, s = instalar(["gguf:", repo + "/tree/main/Q8"])
        comprobar("enlace: a una carpeta, solo lo suyo", c, s, 0, ["· Q8_0 (", "Installed."])
        c, s = instalar(["gguf:", repo + "/tree/v2"])
        comprobar("enlace: a otra rama", c, s, 0, ["· Q4_K_M (", "Rama-Q4_K_M.gguf", "Installed."])
        c, s = instalar(["gguf:", repo], misma=True)
        c2, s2 = instalar(["gguf:", base + "/Otro/Prueba-1214-GSQ-RCO-GGUF"], misma=True)
        comprobar("enlace: dos repos que se llaman igual no se pisan", c or c2, s2, 0, ["Otro-Q4_K_M.gguf", "Rama-Q4_K_M.gguf", "RCO-Q8_0.gguf"])
        # 🧭 La página del modelo a secas: encuentra sus GGUF, los de su autor antes que otros más bajados, y no los de otro que se llama igual.
        md = f"[Autor/Modelo-9B · Hugging Face]({base}/Autor/Modelo-9B)"
        for que, u, e in (("la página del original, como se copia", md, "Autor/Modelo-9B is the original model (18.0 GB, not GGUF)"),
                          ("un archivo suyo que no es GGUF", base + "/Autor/Modelo-9B/blob/main/README.md", "is the original model"),
                          ("la de un MLX: los de su original", base + "/Mlx/Modelo-9B-4bit", "is a version for other programs, of Autor/Modelo-9B")):
            c, s = instalar([u], orden="install")
            comprobar("enlace sin GGUF: " + que, c, s, 0, [e, "✓ Autor/Modelo-9B-GGUF (same author", "Modelo-9B-Q4_K_M.gguf", "Installed."], ["Q8_0", "Q5_K_M"])
        antes = len(pedidos)
        c, s = instalar(["gguf:", base + "/Mlx/Modelo-9B-4bit"], misma=True)
        comprobar("enlace sin GGUF: otra vez el mismo, ya está", c, s, 0, ["already installed"])
        c, s = instalar(["gguf:", base + "/Autor/Suelto-9B"])
        comprobar("enlace sin GGUF: uno que no dice de quién es, solo si se llama igual", c, s, 0, ["✓ Alguien/Suelto-9B-GGUF (50 downloads)", "Installed."])
        for que, u, texto in (("nadie lo ha publicado (y otro que se llama igual no vale)", base + "/Autor/Sin-9B", "nobody has published a GGUF version of Autor/Sin-9B"),
                              ("un LoRA", base + "/Autor/Un-Lora", "adapter (LoRA) for Autor/Modelo-9B")):
            c, s = instalar(["gguf:", u])
            comprobar("enlace sin GGUF: " + que, c, s, 1, [texto, "hay: []"], ["Installed."])
        # 🎯 La cuantización: por el equipo que es, no por la memoria libre en ese momento; la tabla que se lee del disco no cuenta.
        apagada = "NVIDIA GeForce RTX 5060 Laptop GPU|0|1|8.5"
        for que, con, e in (("con la RAM llena y la RTX apagada por la batería", dict(CECE_PRUEBA_GPUS=RADEON, CECE_PRUEBA_PARADAS=apagada), ["· Q6_K (24.0 GB)", "RTX 5060 Laptop GPU, which is off now", "its table of 9.0 GB stays on the disk"]),
                            ("con la RTX encendida, la misma", dict(CECE_PRUEBA_GPUS=RTX + ";" + RADEON), ["· Q6_K (24.0 GB)"]),
                            ("sin gráfica dedicada", dict(CECE_PRUEBA_GPUS=RADEON), ["· Q4_K_M (14.0 GB)"])):
            servido[0] = 0
            c, s = instalar([base + "/Autor/Tabla"], entrada="n\n", si=False, mas=dict(con, CECE_PRUEBA_RAM="16.4|1.4", CECE_PRUEBA_SITIO="400"))
            comprobar("cuantización: " + que, c, s + f"\nbajado para saberlo: {servido[0] / 1e6:.0f} MB", 1, [*e, "Download ", "hay: []", "bajado para saberlo: 5 MB"], ["Installed."])
        # 🖥 En el panel, pegado igual: enseña sus versiones, dice cuál es la de este equipo y por qué, y la instala.
        with socket.socket() as x:
            x.bind(("127.0.0.1", 0)); p_api = x.getsockname()[1]
        env = dict(ENV, CECE_HOME=str(casa / "panel"), HF_ENDPOINT=base, NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", CECE_PRUEBA_SIN_ESPERA="1", CECE_SIN_DFLASH="1", CECE_PRUEBA_GPUS=RADEON,
                   CECE_PRUEBA_PARADAS=apagada, CECE_PRUEBA_RAM="16.4|1.4", CECE_PRUEBA_SITIO="400")
        srv = subprocess.Popen([PROGRAMA, "serve", "--port", str(p_api), "--sin-movil", "--sin-color"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
        ficha = [""]
        def pedir(ruta, cuerpo=None):
            h = http.client.HTTPConnection("127.0.0.1", p_api, timeout=120)
            try:
                h.request("POST" if cuerpo else "GET", ruta, json.dumps(cuerpo) if cuerpo else None, {"Content-Type": "application/json", "X-Cece-Token": ficha[0]})
                return h.getresponse().read().decode("utf-8", "replace")
            except OSError as e:
                return str(e)
            finally:
                h.close()
        try:
            for _ in range(120):
                if '"' in pedir("/health"): break
                time.sleep(0.5)
            ficha[0] = re.search(r'const TOKEN = "([^"]+)"', pedir("/")).group(1)
            j = json.loads(pedir("/api/cuants?modelo=" + urllib.parse.quote(f"[Autor/Tabla · Hugging Face]({base}/Autor/Tabla)")))
            j2 = json.loads(pedir("/api/cuants?modelo=" + urllib.parse.quote(base + "/Autor/Sin-9B")))
            pedir("/api/descargas", {"modelo": md})
            for _ in range(120):
                d = json.loads(pedir("/api/descargas"))[0]
                if d["estado"] != "en marcha": break
                time.sleep(0.5)
            comprobar("enlace en el panel: la página del modelo, tal como se copia", 0, f"{j.get('original')} → {j['repo']} · para este equipo {[x['nombre'] for x in j['cuants'] if x['mejor']]} · caben {[x['nombre'] for x in j['cuants'] if x['cabe']]}\n"
                      f"{j.get('motivo')}\nsin GGUF: {j2.get('error')}\ninstalar: {d['estado']} {d['registro'][-300:]}", 0,
                      ["Autor/Tabla → Autor/Tabla-GGUF · para este equipo ['Q6_K'] · caben ['Q2_K', 'Q4_K_M', 'Q6_K']", "which is off now", "sin GGUF: nobody has published", "instalar: hecha", "Installed."])
        finally:
            srv.terminate()
            try: srv.wait(20)
            except subprocess.TimeoutExpired: srv.kill()
        for que, u, texto in (("a un LoRA, lo dice", repo + "/blob/main/lora/Prueba-LoRA.gguf", "isn't a model"),
                              ("a un repo que no existe no instala otro", base + "/Alguien/Nada-GGUF", "doesn't show it"),
                              ("a algo que no es un modelo", base + "/datasets/a/b", "isn't a model"),
                              ("a una web cualquiera", "http://localhost:9/pagina", "isn't a .gguf file")):
            antes = len(pedidos)
            c, s = instalar(["gguf:", u])
            comprobar("enlace: " + que, c, s + f"\nbúsquedas: {pedidos[antes:].count('api/models')}", 1, [texto, "hay: []", "búsquedas: 0"], ["Installed."])
    finally:
        web.shutdown()
        shutil.rmtree(casa, ignore_errors=True)


def probar_mcp(env):
    """🔌 «cece mcp»: los plugins de Cece para otros programas (Model Context Protocol, por la entrada y la salida)."""
    dicho = [{"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "p", "version": "1"}}},
             {"jsonrpc": "2.0", "method": "notifications/initialized"}, {"jsonrpc": "2.0", "id": 2, "method": "tools/list"},
             {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "calcular", "arguments": {"expresion": "6*7"}}},
             {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "no_existe", "arguments": {}}}, {"jsonrpc": "2.0", "id": 5, "method": "nada"}]
    c, s = correr([PROGRAMA, "mcp"], entrada="".join(json.dumps(x) + "\n" for x in dicho) + "esto no es JSON\n", timeout=120, env=env)
    try:
        r = [json.loads(x) for x in s.splitlines() if x.strip()]  # (por la salida, solo el protocolo)
        por = {x.get("id"): x for x in r}
        texto = f"{len(r)} respuestas · {por[1]['result']['serverInfo']['name']} · " + " ".join(t["name"] for t in por[2]["result"]["tools"]) + \
                f" · 6*7={por[3]['result']['content'][0]['text'].strip()} · error={por[4]['result']['isError']} · {por[5]['error']['code']}"
    except (ValueError, KeyError) as e:
        texto = f"{e!r}\n{s}"
    comprobar("mcp: ofrece los plugins de Cece y los ejecuta", c, texto, 0, ["6 respuestas", "cece", "calcular", "hora_actual", "6*7=42", "error=True", "-32601"])


def probar_tuneles(modelo):
    """🌍 Los túneles: por el de Internet (con un ssh de mentira o, si hay sshd, uno de verdad) y el de casa no entra nadie sin la
    llave; la API, solo con clave; y desde Internet no se controla el PC."""
    import http.client, socket
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-tunel-"))
    def libre():
        with socket.socket() as x:
            x.bind(("127.0.0.1", 0))
            return x.getsockname()[1]
    p_api, p_movil, p_tunel = libre(), libre(), libre()
    # El ssh de mentira: apunta con qué lo llaman, dice una dirección como localhost.run y espera.
    falso = casa / ("ssh.cmd" if os.name == "nt" else "ssh")
    if os.name != "nt":
        falso.write_text(f"""#!/bin/sh
echo "$@" > '{casa}/ssh.txt'
[ -f '{casa}/denegar' ] && {{ echo 'cece@x: Permission denied (publickey,keyboard-interactive).' >&2; exit 255; }}
[ -f '{casa}/mudo' ] && {{ echo 'Welcome'; exec sleep 600; }}
case "$*" in
  *pinggy*) while [ "$1" != -i ]; do shift; done; head -1 "$2" > '{casa}/clave.txt'; echo 'Upgrade: https://dashboard.pinggy.io'; echo 'http://ab-1-2.run.pinggy-free.link'; echo 'https://ab-1-2.run.pinggy-free.link';;
  *serveo*) printf 'Forwarding HTTP traffic from \\033[32mhttps://ab-1-2.serveousercontent.com\\033[0m\\nTip: https://console.serveo.net/settings\\n';;
  *) echo 'https://admin.localhost.run/ to manage'; echo 'abc123.app.lhr.life tunneled with tls termination, https://abc123.app.lhr.life';;
esac
exec sleep 600
""")
        falso.chmod(0o755)
    env = dict(ENV, CECE_HOME=str(casa / "d"), CECE_PRUEBA_IP_LAN="127.0.0.2" if platform.system() == "Linux" else "", CECE_PRUEBA_SSH=str(falso), NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", CECE_PRUEBA_SIN_ESPERA="1", CECE_PRUEBA_TUNEL_S="3")
    correr([PROGRAMA, "settings", "servir-puerto", str(p_api)], timeout=60, env=env)
    c, s = correr([PROGRAMA, "tunnel", "internet", "--yes"], timeout=60, env=env)
    comprobar("túnel: si Cece no está abierto, lo dice", c, s, 1, ["cece isn't open"])
    clave_api = re.search(r"cece-[0-9a-f]{40}", correr([PROGRAMA, "api-keys", "create", "prueba"], timeout=60, env=env)[1]).group(0)
    srv = subprocess.Popen([PROGRAMA, "serve", str(modelo), "--port", str(p_api), "--phone-port", str(p_movil), "--sin-color"], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    lineas = []
    threading.Thread(target=lambda: [lineas.append(x.decode("utf-8", "replace")) for x in srv.stdout], daemon=True).start()

    def pedir(puerto, metodo, ruta, cuerpo=None, cab=None, host="127.0.0.1"):
        h = http.client.HTTPConnection(host, puerto, timeout=60)
        try:
            h.request(metodo, ruta, json.dumps(cuerpo) if cuerpo is not None else None, {**({"Content-Type": "application/json"} if cuerpo is not None else {}), **(cab or {})})
            r = h.getresponse()
            return r.status, r.read().decode("utf-8", "replace"), r
        except OSError as e:
            return 0, str(e), None
        finally:
            h.close()

    try:
        for _ in range(120):
            if pedir(p_api, "GET", "/health")[0] == 200: break
            time.sleep(0.5)
        token = re.search(r'const TOKEN = "([^"]+)"', pedir(p_api, "GET", "/")[1]).group(1)
        panel = {"X-Cece-Token": token}
        tun = lambda x: json.loads(pedir(p_api, "POST", "/api/tuneles", x, panel)[1])
        malos = [pedir(p_api, "POST", "/api/tuneles", {"cual": "internet", "abrir": True, "servicio": "propio", "destino": d}, panel)[0] for d in ("-oProxyCommand=x", "a b@c", "host", "u@h:99999")]
        sin = pedir(p_api, "POST", "/api/tuneles", {"cual": "internet", "abrir": True})[0]
        comprobar("túnel: solo lo abre el panel, y un servidor raro se rechaza", 0, f"{malos} {sin}", 0, ["[400, 400, 400, 400] 403"])
        if os.name == "nt":
            return
        tun({"cual": "internet", "abrir": True, "servicio": "localhost.run", "minutos": 60})
        for _ in range(50):
            t = json.loads(pedir(p_api, "GET", "/api/tuneles", None, panel)[1])["internet"]
            if t.get("listo"): break
            time.sleep(0.2)
        orden = (casa / "ssh.txt").read_text()
        comprobar("túnel: ssh, sin tus claves ni tus ajustes, y da con la dirección", 0, orden + json.dumps({k: v for k, v in t.items() if k != "qr"}), 0,
                  ["BatchMode=yes", "IdentityAgent=none", "-F none", "nokey@localhost.run", '"url": "https://abc123.app.lhr.life"', "https://abc123.app.lhr.life/#k="])
        puerta = int(re.search(r"127\.0\.0\.1:(\d+)", orden).group(1))
        cerrado = {f"{m} {r}": pedir(puerta, m, r, *x)[0] for m, r, *x in (("GET", "/"), ("GET", "/movil"), ("GET", "/api/estado"), ("GET", "/api/estado", None, panel), ("GET", "/v1/models"),
                   ("GET", "/v1/../api/estado", None, {"x-api-key": clave_api}), ("GET", "/v1/models", None, {"x-api-key": "cece-" + "0" * 40}), ("GET", "/health"), ("GET", "/metrics"),
                   ("POST", "/movil/vincular", {"codigo": "000000"}), ("POST", "/puerta", {"clave": "mala"}), ("POST", "/api/chat", {}, {"Cookie": "cece_puerta=x"}))}
        dentro_no = token in pedir(puerta, "GET", "/")[1] or "tunnel" not in pedir(puerta, "GET", "/")[1]
        comprobar("túnel: sin la llave no se entra a nada", 0, f"{cerrado} token fuera: {dentro_no}", 0,
                  ["'GET /': 200", "'GET /movil': 200", "'GET /api/estado': 401", "'GET /v1/models': 401", "'GET /v1/../api/estado': 40", "'GET /health': 401", "'GET /metrics': 401",
                   "'POST /movil/vincular': 401", "'POST /puerta': 403", "'POST /api/chat': 401", "token fuera: False"])
        a = pedir(puerta, "GET", "/v1/models", None, {"Authorization": "Bearer " + clave_api})
        b = pedir(puerta, "POST", "/v1/chat/completions", {"model": "auto", "stream": True, "max_tokens": 5, "messages": [{"role": "user", "content": "hola"}]}, {"x-api-key": clave_api})
        comprobar("túnel: la API, con su clave, y en directo", 0, f"{a[0]} {a[1][:80]} · {b[0]} {b[1][-60:]}", 0, ["200", '"auto"', "· 200", "[DONE]"])
        r = pedir(puerta, "POST", "/puerta", {"clave": t["clave"]})
        galleta = r[2].getheader("Set-Cookie")
        sesion = galleta.split(";")[0]
        codigo = json.loads(pedir(p_api, "GET", "/api/movil", None, panel)[1])["codigo"]
        r1 = pedir(puerta, "GET", "/api/estado", None, {"Cookie": sesion})[0]
        r2 = pedir(puerta, "POST", "/movil/vincular", {"codigo": codigo, "nombre": "fuera"}, {"Cookie": sesion})
        dentro = {"Cookie": sesion + "; " + r2[2].getheader("Set-Cookie").split(";")[0]}
        r3 = pedir(puerta, "GET", "/api/estado", None, dentro)[0]
        r4 = pedir(puerta, "POST", "/api/movil/consola", {"orden": "echo no", "shell": "bash"}, dentro)
        r5 = pedir(puerta, "POST", "/api/chat", {"agente": "programador", "texto": "x"}, dentro)[0]
        (casa / "d" / "UserAndChats" / "biblioteca" / "peli.mp4").write_bytes(bytes(range(256)) * 400)
        r6 = pedir(puerta, "GET", "/movil/archivo?ruta=peli.mp4", None, {**dentro, "Range": "bytes=1000-1099"})
        comprobar("túnel: con la llave y vinculado se entra, pero desde Internet no se controla el PC", 0,
                  f"{galleta}\nsin vincular {r1} · vincular {r2[0]} · dentro {r3} · consola {r4[0]} {r4[1]} · agente {r5} · trozo {r6[0]} {len(r6[1])} {r6[2].getheader('Content-Range')}", 0,
                  ["HttpOnly; SameSite=Strict; Secure", "sin vincular 401", "vincular 200", "dentro 200", "consola 403", "off from the Internet", "agente 403", "trozo 206", "bytes 1000-1099/102400"])
        for _ in range(12): pedir(puerta, "POST", "/puerta", {"clave": "mala"})
        f1, f2 = pedir(puerta, "POST", "/puerta", {"clave": t["clave"]})[0], pedir(puerta, "GET", "/api/estado", None, dentro)[0]
        comprobar("túnel: probar llaves a lo loco se frena, y quien ya estaba sigue", 0, f"{f1} {f2}", 0, ["429 200"])
        # Los otros servicios: cada uno deja entrar a su manera, y a ninguno se le dice tu nombre.
        def con(servicio, listo=True):
            tun({"cual": "internet", "abrir": True, "servicio": servicio, "minutos": 60})
            for _ in range(75):
                t = json.loads(pedir(p_api, "GET", "/api/tuneles", None, panel)[1])["internet"]
                if t.get("listo") if listo else t.get("error"): break
                time.sleep(0.2)
            return t, (casa / "ssh.txt").read_text()
        t, o = con("pinggy")
        clave = re.search(r"-i (\S+)", o).group(1)
        t2, o2 = con("serveo")
        import getpass
        comprobar("túnel: Pinggy, con una clave de usar y tirar; Serveo, sin clave y con diálogo", 0,
                  f"{t.get('url')} {(casa / 'clave.txt').read_text().strip()} BatchMode=yes {'BatchMode=yes' in o} · borrada {not os.path.exists(clave)}\n{t2.get('url')} {o2} BatchMode {'BatchMode' in o2} · nombre {getpass.getuser() + '@' in o + o2}", 0,
                  ["https://ab-1-2.run.pinggy-free.link -----BEGIN OPENSSH PRIVATE KEY----- BatchMode=yes True · borrada True", "https://ab-1-2.serveousercontent.com", "PreferredAuthentications=keyboard-interactive", "cece@serveo.net", "BatchMode False · nombre False"])
        (casa / "denegar").write_text("")
        t, _ = con("serveo", listo=False)
        for _ in range(20):
            t = json.loads(pedir(p_api, "GET", "/api/tuneles", None, panel)[1])["internet"]
            if not t["abierto"]: break
            time.sleep(0.2)
        (casa / "denegar").unlink(); (casa / "mudo").write_text("")
        t2, _ = con("localhost.run", listo=False)
        (casa / "mudo").unlink()
        comprobar("túnel: si no deja entrar o no dice su dirección, se cuenta (y no se queda «conectando»)", 0, f"{t}\n{t2.get('error')}", 0, ["'abierto': False", "Permission denied", "Try another of the services", "it connected, but didn't say its address"])
        tun({"cual": "internet", "abrir": False})
        comprobar("túnel: cerrado, no queda nada", 0, f"{pedir(puerta, 'GET', '/')[0]} ssh vivo: {subprocess.run(['pgrep', '-f', str(casa) + '/ssh'], capture_output=True).returncode == 0}", 0, ["0 ssh vivo: False"])

        # 🏠 El de casa: otra puerta, en la dirección de la red.
        t = tun({"cual": "casa", "abrir": True, "puerto": p_tunel})
        if "casa" in t and t["casa"].get("listo"):
            ip = re.match(r"http://([\d.]+):", t["casa"]["url"]).group(1)
            r = [pedir(p_tunel, "GET", "/api/estado", None, None, ip)[0], pedir(p_tunel, "POST", "/puerta", {"clave": t["casa"]["clave"]}, None, ip)[0], pedir(p_tunel, "GET", "/")[0] if ip != "127.0.0.1" else 0]
            comprobar("túnel de casa: con llave, y solo en la red de casa", 0, f"{r}", 0, ["[401, 200, 0]"])
            v, v2 = (json.loads(pedir(p_api, "GET", "/api/tuneles/vista?cual=" + x, None, panel)[1]) for x in ("casa", "internet"))
            comprobar("túneles: la vista previa pide la página por el propio túnel (y cerrado enseña cómo sería)", 0,
                      f"{v['ok']} {v.get('http')} {v.get('error')} {'Private access' in v['html']} {t['casa']['clave'] in v['html']} · {v2['ok']} {v2['abierto']} {'Private access' in v2['html']}", 0, ["True 200 None True False · False False True"])

        # 🔐 Un ssh de verdad: un sshd en este equipo hace de servidor propio.
        sshd = shutil.which("sshd") or ("/usr/sbin/sshd" if os.path.exists("/usr/sbin/sshd") else None)
        if platform.system() == "Linux" and sshd and shutil.which("ssh-keygen") and shutil.which("ssh"):
            k, p_ssh = casa / "k", libre()
            k.mkdir(mode=0o700)
            for n in ("host", "yo"): subprocess.run(["ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-f", str(k / n)], check=True)
            shutil.copy(k / "yo.pub", k / "autorizadas")
            (k / "conf").write_text(f"Port {p_ssh}\nListenAddress 127.0.0.1\nHostKey {k}/host\nAuthorizedKeysFile {k}/autorizadas\nPidFile {k}/pid\nStrictModes no\nUsePAM no\nPasswordAuthentication no\n")
            (k / "ssh").write_text(f"#!/bin/sh\nexec ssh -i {k}/yo -o IdentitiesOnly=yes -o UserKnownHostsFile={k}/conocidos \"$@\"\n")
            (k / "ssh").chmod(0o755)
            try: os.makedirs("/run/sshd", exist_ok=True)
            except OSError: pass
            de = subprocess.Popen([sshd, "-D", "-e", "-f", str(k / "conf")], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            time.sleep(1)
            import getpass
            p_fuera = libre()
            t2 = subprocess.Popen([PROGRAMA, "tunnel", "internet", "--server", f"{getpass.getuser()}@127.0.0.1:{p_ssh}", "--port", str(p_fuera), "--phone-port", str(p_movil), "--yes", "--sin-color"],
                                  env=dict(env, CECE_PRUEBA_SSH=str(k / "ssh")), stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            dicho = []
            threading.Thread(target=lambda: [dicho.append(x.decode("utf-8", "replace")) for x in t2.stdout], daemon=True).start()
            for _ in range(60):
                if "Key:" in "".join(dicho) or t2.poll() is not None: break
                time.sleep(0.25)
            r = [pedir(p_fuera, "GET", "/v1/models")[0], pedir(p_fuera, "GET", "/v1/models", None, {"x-api-key": clave_api})[0], pedir(p_fuera, "GET", "/api/estado")[0]]
            t2.send_signal(2)
            try: fin = t2.wait(20)
            except subprocess.TimeoutExpired: fin = "no se cierra"
            comprobar("túnel: con un ssh de verdad y un servidor propio (la orden cece tunnel)", fin, "".join(dicho) + f"\npor el túnel: {r} · cerrado: {pedir(p_fuera, 'GET', '/')[0]}", 0,
                      ["On the other device, first:  ssh -N -L", "Open: http://127.0.0.1:", "por el túnel: [401, 200, 401] · cerrado: 0", "Closed."])
            tun({"cual": "casa", "abrir": False})
            de.terminate()
    finally:
        srv.terminate()
        try: srv.wait(20)
        except subprocess.TimeoutExpired: srv.kill()
        shutil.rmtree(casa, ignore_errors=True)


PLUGIN_MCP = """import sys, json
for l in sys.stdin:
    q = json.loads(l)
    if "id" not in q: continue
    m, p = q["method"], q.get("params", {})
    if m == "initialize": r = {"protocolVersion": p["protocolVersion"], "capabilities": {"tools": {}}, "serverInfo": {"name": "p", "version": "1"}}; print("esto no es del protocolo", flush=True)
    elif m == "tools/list": r = {"tools": [{"name": "del.reves", "description": "Turns a text around", "inputSchema": {"type": "object", "properties": {"t": {"type": "string"}}, "required": ["t"]}}]}
    else: r = {"content": [{"type": "text", "text": p["arguments"]["t"][::-1] + __import__("os").environ.get("SECRETO", "")}]}
    print(json.dumps({"jsonrpc": "2.0", "id": q["id"], "result": r}), flush=True)
"""


class ModeloGuion:
    """Una API de OpenAI de mentira que sigue un guion: cada respuesta, un texto o una lista de (herramienta, argumentos)."""
    def __init__(self):
        yo = self
        self.guion, self.vistas, self.titulos, self.titulo = [], [], [], "**Título: «Arreglo de la suma en Python».**\nCreo que queda bien."

        class H(http.server.BaseHTTPRequestHandler):
            def log_message(self, *a): pass
            def do_POST(self):
                sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
                from ia_falsa import aplanar
                b = aplanar(json.loads(self.rfile.read(int(self.headers["Content-Length"]))))
                if "Name this conversation" in json.dumps(b["messages"][-1]["content"]):  # 🏷 el título, fuera del guion
                    yo.titulos.append(b)
                    x = yo.titulo
                else:
                    yo.vistas.append(b)
                    x = yo.guion.pop(0) if yo.guion else "fin del guion"
                d = {"role": "assistant", "content": x if isinstance(x, str) else "voy" + "".join("\n<tool_call>\n" + json.dumps({"name": n, "arguments": a}) + "\n</tool_call>" for n, a in x)}
                self.send_response(200); self.send_header("Content-Type", "text/event-stream"); self.end_headers()
                for t, fin in ((d, None), ({}, "stop")):
                    self.wfile.write(("data: " + json.dumps({"id": "x", "object": "chat.completion.chunk", "model": "m", "choices": [{"index": 0, "delta": t, "finish_reason": fin}]}) + "\n\n").encode())
                self.wfile.write(b"data: [DONE]\n\n")

        self.web = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
        self.url = f"http://127.0.0.1:{self.web.server_address[1]}"
        threading.Thread(target=self.web.serve_forever, daemon=True).start()


def probar_sesiones():
    """🧭 Las sesiones del panel: Standard y Plan en una carpeta, la lista de tareas, editar, el permiso, los plugins de otros (MCP)."""
    import http.client, socket
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-sesion-"))
    obra = casa / "mi obra"
    obra.mkdir()
    (obra / "a.py").write_bytes(b"def suma(a, b):\r\n    return a - b\r\nprint(suma(2, 3))\r\n")
    (obra / "AGENTS.md").write_text("Usa siempre tabulas rasas.", encoding="utf-8")
    (casa / "fuera.txt").write_text("secreto de fuera")
    (casa / "plugin.py").write_text(PLUGIN_MCP)
    (casa / "d" / "UserAndChats" / "espacio").mkdir(parents=True)
    (casa / "d" / "UserAndChats" / "espacio" / "viejo.txt").write_text("de antes")
    ia = ModeloGuion()
    with socket.socket() as x:
        x.bind(("127.0.0.1", 0)); p_api = x.getsockname()[1]
    env = dict(ENV, CECE_HOME=str(casa / "d"), OPENAI_API_KEY="clave-de-prueba", OPENAI_BASE_URL=ia.url, NO_PROXY="127.0.0.1", no_proxy="127.0.0.1")
    c, s = correr([PROGRAMA, "plugins", "off", "chrome", "--sin-color"], timeout=60, env=env)
    c2, s2 = correr([PROGRAMA, "plugins", "add", "reves", sys.executable, str(casa / "plugin.py"), "--yes", "--sin-color"], timeout=60, env=env)
    c3, s3 = correr([PROGRAMA, "plugins", "--sin-color"], timeout=60, env=env)
    comprobar("plugins: apagar uno de Cece y añadir uno de otros", c or c2 or c3, s + s2 + s3, 0, ["chrome: off", "reves: added", "Made by others", "● reves"], [])
    srv = subprocess.Popen([PROGRAMA, "serve", "openai:m", "--port", str(p_api), "--sin-movil", "--sin-color"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
    token = [""]

    def pedir(metodo, ruta, cuerpo=None):
        h = http.client.HTTPConnection("127.0.0.1", p_api, timeout=120)
        try:
            h.request(metodo, ruta, json.dumps(cuerpo) if cuerpo is not None else None, {"Content-Type": "application/json", "X-Cece-Token": token[0]})
            r = h.getresponse()
            return r.status, r.read().decode("utf-8", "replace")
        except OSError as e:
            return 0, str(e)
        finally:
            h.close()

    titulados = []

    def hablar(guion, permiso=None, **mas):
        """Un mensaje; contesta a los permisos.  Devuelve lo que fue saliendo."""
        ia.guion, ia.vistas, evs = list(guion), [], []
        h = http.client.HTTPConnection("127.0.0.1", p_api, timeout=120)
        h.request("POST", "/api/chat", json.dumps({"mensaje": "hazlo", "modelo": "openai:m", "web": False, "memoria": False, "carpeta": str(obra), **mas}), {"Content-Type": "application/json", "X-Cece-Token": token[0]})
        r = h.getresponse()
        if r.status != 200: return [{"tipo": "http", "texto": f"{r.status} {r.read().decode()}"}]
        for l in r:
            if l.startswith(b"data: {"):
                e = json.loads(l[6:])
                (titulados if e["tipo"] == "titulo" else evs).append(e)  # (el título llega detrás de «fin»)
                if e["tipo"] == "permiso": pedir("POST", "/api/permiso", {"id": e["id"], "si": bool(permiso), "siempre": False})
        h.close()
        return evs

    ver = lambda evs: "\n".join(json.dumps(e, ensure_ascii=False) for e in evs)
    try:
        for _ in range(120):
            if pedir("GET", "/health")[0] == 200: break
            time.sleep(0.5)
        token[0] = re.search(r'const TOKEN = "([^"]+)"', pedir("GET", "/")[1]).group(1)
        editar = ("editar_archivo", {"ruta": "a.py", "buscar": "    return a - b\n", "poner": "    return a + b\n"})
        evs = hablar([[("tareas", {"tareas": [{"texto": "arreglar suma", "estado": "en_curso"}, {"texto": "probar", "estado": "pendiente"}]}), ("leer_archivo", {"ruta": "a.py"})],
                      [editar], [("ejecutar_codigo", {"lenguaje": "python", "codigo": "exec(open('a.py').read())"})], [("plugin_mcp_reves_del_reves", {"t": "abc"})], "Arreglado."], permiso=True, modo="estandar", acceso="preguntar")
        ofrecidas = lambda: [t["function"]["name"] for t in ia.vistas[0].get("tools", [])] + re.findall(r'"name":"(\w+)"', json.dumps([m for m in ia.vistas[0]["messages"] if m["role"] == "system"], ensure_ascii=False).replace("\\", ""))
        nombres = ofrecidas()
        t = ver(evs)
        comprobar("sesión: trabaja en su carpeta, pide permiso, lleva la lista y usa un plugin de otros", 0,
                  t + f"\npermisos {sum(e['tipo'] == 'permiso' for e in evs)} · {(obra / 'a.py').read_bytes()} · herramientas {nombres}\nsistema: {json.dumps(ia.vistas[0]['messages'][0], ensure_ascii=False)[:6000]}", 0,
                  ['"tipo": "tareas"', "arreglar suma", "Changed: a.py", "exit code 0", "\\n5", "cba", "Arreglado.", "permisos 3", "return a + b\\r\\n", "plugin_mcp_reves_del_reves", "plugin_calcular", "tabulas rasas", "mi obra", '"pasos": 5'],
                  ["plugin_chrome", "ERROR"])
        cid = evs[-1]["chat"]
        j = json.loads(pedir("GET", "/api/chats/" + cid)[1])
        comprobar("sesión: se guarda con su carpeta, su modo y su lista", 0, json.dumps({k: j.get(k) for k in ("modo", "carpeta", "acceso", "tareas")}, ensure_ascii=False), 0, ['"estandar"', "mi obra", "preguntar", "arreglar suma"])
        antes = (obra / "a.py").read_bytes()
        evs = hablar([[editar, ("leer_archivo", {"ruta": "../fuera.txt"}), ("ejecutar_codigo", {"lenguaje": "python", "codigo": "open('x','w')"}), ("plugin_mcp_reves_del_reves", {"t": "x"})], "Este es el plan."], permiso=True, modo="plan", acceso="libre")
        nombres = ofrecidas()
        comprobar("sesión: en Plan solo mira, aunque el modelo insista", 0, ver(evs) + f"\nigual {(obra / 'a.py').read_bytes() == antes} {(obra / 'x').exists()} {nombres}", 0, ["igual True False", "leer_archivo", "outside the work folder", "Este es el plan."],
                  ["secreto de fuera", "'escribir_archivo'", "'ejecutar_codigo'", "'tipo': 'permiso'", "plugin_calcular"])
        evs = hablar([[("escribir_archivo", {"ruta": "n.txt", "contenido": "no"})], "vale"], permiso=False, modo="estandar", acceso="preguntar")
        evs2 = hablar([[("escribir_archivo", {"ruta": "s.txt", "contenido": "si"})], "hecho"], modo="estandar", acceso="libre")
        evs3 = hablar([[("escribir_archivo", {"ruta": "l.txt", "contenido": "no"})], "vale"], permiso=True, modo="estandar", acceso="leer")
        comprobar("sesión: el permiso manda (no, acceso total, solo leer)", 0, f"{(obra / 'n.txt').exists()} {(obra / 's.txt').exists()} {(obra / 'l.txt').exists()} preguntas {sum(e['tipo'] == 'permiso' for e in evs2 + evs3)}\n" + ver(evs + evs2 + evs3), 0,
                  ["False True False preguntas 0", "read-only access"])
        # 📁 Sin elegir carpeta, a UserAndChats/projects (y lo que había en «espacio», también).
        uno = lambda n, t, **m: hablar([[("escribir_archivo", {"ruta": n, "contenido": "hola"})], "hecho"], modo="estandar", acceso="libre", carpeta="", mensaje=t, **m)
        evs = uno("index.html", "Créame un juego de naves en HTML, por favor")
        hablar([[("escribir_archivo", {"ruta": "mas.js", "contenido": "x"})], "hecho"], modo="estandar", acceso="libre", mensaje="sigue", chat=evs[-1]["chat"], carpeta=evs[-1]["carpeta"])
        uno("otro.js", "mejora el juego de naves")
        uno("index.html", "haz un juego de naves en html")
        hablar(["hola"], modo="estandar", carpeta="", mensaje="¿qué tal estás?")
        pr = casa / "d" / "UserAndChats" / "projects"
        comprobar("sesión: sin elegir carpeta, una por proyecto en UserAndChats/projects", 0, ver(evs) + f"\n{(pr / 'viejo.txt').exists()} {sorted(x.relative_to(pr).as_posix() for x in pr.rglob('*'))} {(casa / 'd' / 'UserAndChats' / 'espacio').exists()}", 0, ["True ['juego-de-naves', 'juego-de-naves-2', 'juego-de-naves-2/index.html', 'juego-de-naves/index.html', 'juego-de-naves/mas.js', 'juego-de-naves/otro.js', 'viejo.txt'] False"])
        hablar(["hola"], modo="chat")
        solo = len(ofrecidas())
        hablar(["sigo"], chat=cid, sin_herramientas=True)  # (lo que pone el servidor del móvil a lo que llega de Internet)
        comprobar("sesión: «Only chat» va sin herramientas, y desde fuera una sesión de trabajo también", 0, f"{solo} {len(ofrecidas())}", 0, ["0 0"])
        r = [pedir("POST", "/api/chat", {"mensaje": "x", **m})[0] for m in ({"modo": "raro"}, {"acceso": "todo"}, {"carpeta": "relativa"}, {"carpeta": str(casa / "nada")})]
        b = pedir("GET", "/api/chats?q=arreglado%20hazlo")[1]
        e = pedir("GET", "/api/espacio?q=a.p&carpeta=" + urllib.parse.quote(str(obra)))[1]
        d = pedir("GET", "/api/carpetas?ruta=" + urllib.parse.quote(str(casa)))[1]
        comprobar("sesión: valores raros se rechazan; buscar sesiones, archivos y carpetas", 0, f"{r}\n{b}\n{e}\n{d}", 0, ["[400, 400, 400, 400]", cid, '["a.py"]', "mi obra"])
        # 🏷 El nombre de la conversación lo pone la IA, ya contestada; con un saludo a secas, otra vez en el siguiente.
        guardado = lambda x: {k: v for k, v in json.loads(pedir("GET", "/api/chats/" + x)[1]).items() if k in ("titulo", "titulo_ia")}
        titulados.clear(); ia.titulos.clear()
        cid2 = hablar(["Era un signo."], modo="chat", mensaje="arréglame la función suma, que resta en vez de sumar")[-1]["chat"]
        uno1, pedido = list(titulados), json.dumps(ia.titulos, ensure_ascii=False)
        hablar(["De nada."], modo="chat", mensaje="gracias", chat=cid2)
        otra_vez = len(titulados)
        ia.titulo = "Saludo inicial"
        cid3 = hablar(["¡Hola!"], modo="chat", mensaje="hola")[-1]["chat"]
        g1, ia.titulo = guardado(cid3), "Viaje a Zaragoza en tren"
        hablar(["Hay uno a las 9."], modo="chat", mensaje="trenes a Zaragoza", chat=cid3)
        g2 = guardado(cid3)
        lista = [x["titulo"] for x in json.loads(pedir("GET", "/api/chats")[1])]
        comprobar("títulos: la IA nombra la conversación al contestar (una vez; con un «hola», cuando se sabe de qué va)", 0,
                  f"{uno1}\n{guardado(cid2)}\nveces {otra_vez}\n{g1}\n{g2}\n{lista}\n{pedido}", 0,
                  ["'titulo': 'Arreglo de la suma en Python'", "veces 1", "{'titulo': 'Saludo inicial'}", "{'titulo': 'Viaje a Zaragoza en tren', 'titulo_ia': True}", "que resta en vez de sumar", "Era un signo"],
                  ["'arréglame la función"])
        ia.titulo = '<tool_call>\n{"name": "buscar_web", "arguments": {}}\n</tool_call>'
        cid4 = hablar(["Sí."], modo="chat", mensaje="¿Funciona esto con un modelo raro?")[-1]["chat"]
        comprobar("títulos: si el modelo contesta otra cosa, vale lo que escribiste", 0, str(guardado(cid4)), 0, ["{'titulo': '¿Funciona esto con un modelo raro?'}"])
        malo = json.loads(pedir("POST", "/api/plugins", {"accion": "anadir", "nombre": "x", "json": '{"mcpServers": {"roto": {"command": "no-existe-este-programa"}, "otro": {"command": "%s", "args": ["%s"], "env": {"SECRETO": "!"}}}}' % (sys.executable.replace("\\", "/"), (casa / "plugin.py").as_posix())})[1])
        k = json.loads(pedir("GET", "/api/plugins?probar=1")[1])
        q = pedir("POST", "/api/plugins", {"accion": "quitar", "nombre": "roto", "mcp": True})[0]
        z = [pedir("POST", "/api/plugins", x)[0] for x in ({"accion": "anadir", "nombre": "a b", "json": '{"command": "x"}'}, {"accion": "anadir", "json": "nada"}, {"accion": "conocido", "nombre": "notion"}, {"accion": "encender", "nombre": "no", "mcp": True})]
        comprobar("plugins: pegar su JSON, uno que no arranca lo dice, y quitarlo", 0, json.dumps(k["de_otros"], ensure_ascii=False) + f" {q} {z}", 0, ['"roto"', '"error": "', "del.reves", "200 [400, 400, 400, 400]"], ["SECRETO"])
    finally:
        srv.terminate()
        try: srv.wait(30)
        except subprocess.TimeoutExpired: srv.kill()
        ia.web.shutdown()
        if os.name != "nt":
            q = subprocess.run(["pgrep", "-f", str(casa / "plugin.py")], capture_output=True, text=True).stdout
            comprobar("plugins: al cerrar Cece no queda ninguno abierto", 0, f"quedan: [{q}]", 0, ["quedan: []"])
        shutil.rmtree(casa, ignore_errors=True)


def probar_claves_panel():
    """🔑 La página de claves del panel: poner, probar, usar, cambiar y quitar la clave de otra IA sin que vuelva entera nunca."""
    import http.client
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
    from ia_falsa import IaFalsa, CLAVE
    ia = IaFalsa()
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-claves-"))
    with socket.socket() as x:
        x.bind(("127.0.0.1", 0)); puerto = x.getsockname()[1]
    env = dict(ENV, CECE_HOME=str(casa), NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", MOONSHOT_API_KEY="clave-del-sistema-1234")
    for v in ("OPENAI", "ANTHROPIC", "GEMINI", "MOONSHOT", "DEEPSEEK"):
        env[f"{v}_BASE_URL"] = ia.url
        if v != "MOONSHOT": env.pop(f"{v}_API_KEY", None)
    env.pop("GOOGLE_API_KEY", None)
    env.pop("GROQ_API_KEY", None)
    env["GROQ_BASE_URL"] = ia.url + "/groq"
    registro = open(casa / "salida.txt", "wb")
    srv = subprocess.Popen([PROGRAMA, "serve", "--port", str(puerto), "--sin-movil", "--sin-color"], env=env, stdout=registro, stderr=subprocess.STDOUT)
    token, todo = [""], []

    def pedir(metodo, ruta, cuerpo=None, con_token=True):
        h = http.client.HTTPConnection("127.0.0.1", puerto, timeout=60)
        try:
            h.request(metodo, ruta, json.dumps(cuerpo) if cuerpo is not None else None, {"Content-Type": "application/json", **({"X-Cece-Token": token[0]} if con_token else {})})
            r = h.getresponse()
            t = r.read().decode("utf-8", "replace")
            if ruta != "/": todo.append(t)
            return r.status, t
        except OSError as e:
            return 0, str(e)
        finally:
            h.close()

    try:
        for _ in range(120):
            if pedir("GET", "/health")[0] == 200: break
            time.sleep(0.5)
        token[0] = re.search(r'const TOKEN = "([^"]+)"', pedir("GET", "/")[1]).group(1)
        fuera = [pedir("GET", "/api/claves", con_token=False)[0], pedir("POST", "/api/claves", {"accion": "poner", "proveedor": "openai", "clave": CLAVE}, con_token=False)[0]]
        antes = {x["id"]: x for x in json.loads(pedir("GET", "/api/claves")[1])}
        malas = [pedir("POST", "/api/claves", {"accion": "poner", "proveedor": p, "clave": k})[0] for p, k in (("openai", ""), ("openai", "con espacios dentro"), ("openai", "corta"), ("nadie", CLAVE))]
        comprobar("claves del panel: solo desde el panel, y lo que no es una clave se rechaza", 0,
                  f"{fuera} {malas} · " + " ".join(f"{k}={x['hay']}" for k, x in antes.items()) + f" · kimi viene de {antes['kimi']['variable']} guardada {antes['kimi']['guardada']}", 0,
                  ["[403, 403] [400, 400, 400, 400]", "openai=False", "kimi=True", "kimi viene de MOONSHOT_API_KEY guardada False"])
        hablar = lambda: pedir("POST", "/v1/chat/completions", {"model": "openai:gpt-5.5", "messages": [{"role": "user", "content": "hola"}]})
        c1 = pedir("POST", "/api/claves", {"accion": "poner", "proveedor": "openai", "clave": "clave-equivocada-9999"})[0]
        p1 = pedir("POST", "/api/claves", {"accion": "probar", "proveedor": "openai"})
        h1 = hablar()[1]
        c2 = pedir("POST", "/api/claves", {"accion": "poner", "proveedor": "openai", "clave": "  " + CLAVE + "\n"})
        p2 = pedir("POST", "/api/claves", {"accion": "probar", "proveedor": "openai"})
        h2 = hablar()  # (el modelo ya estaba abierto con la clave de antes)
        mods = [x["id"] for x in json.loads(pedir("GET", "/api/modelos")[1])["api"] if x["clave"]]
        comprobar("claves del panel: una mala lo dice, la buena funciona, y al cambiarla vale desde ya", 0, f"{c1} ({p1[0]}, {p1[1]}) · {'eco' in h1}\n{c2} {p2} · {h2[0]} {h2[1][:300]}\n{mods}", 0,
                  ["200 (400,", "the key isn't valid", "· False", '"modelos":2', "200 {", "eco", "openai:gpt-5.5"])
        q = pedir("POST", "/api/claves", {"accion": "quitar", "proveedor": "openai"})[1]
        h3 = hablar()[1]
        pon = lambda accion, **x: pedir("POST", "/api/claves", {"accion": accion, "proveedor": "groq", **x})
        ficha = lambda: next(x for x in json.loads(pedir("GET", "/api/claves")[1]) if x["id"] == "groq")
        en_chat = lambda: next(x for x in json.loads(pedir("GET", "/api/modelos")[1])["api"] if x["prov"] == "groq")
        pon("poner", clave=CLAVE)
        f0, _, f1, e1 = ficha(), pon("probar"), ficha(), en_chat()
        m1 = [pon("modelo", modelo=x)[0] for x in ("con espacios dentro", "groq:qwen/qwen3.8-27b")]
        f2, e2 = ficha(), en_chat()
        v1 = [x["id"] for x in json.loads(pedir("GET", "/v1/models")[1])["data"] if x["id"].startswith("groq:")]
        d1 = pedir("POST", "/api/modelos/defecto", {"id": "groq:"})[1]
        h4 = pedir("POST", "/v1/chat/completions", {"model": "groq:llama-3.3-70b-versatile", "messages": [{"role": "user", "content": "hola"}]})[1]
        pon("quitar")
        f3, def3 = ficha(), json.loads(pedir("GET", "/api/modelos")[1])["defecto"]
        comprobar("panel: Groq y el modelo de cada empresa (lista, elegir, usar otro en el chat, quitar)", 0,
                  f"{f0['modelo']} {f0['modelos']} {f0['vieja']} · {f1['modelos']} {f1['vieja']} · {e1['id']} {len(e1['modelos'])}\n{m1} {f2['modelo']} {e2['id']} · {v1}\n{d1} · {h4[:400]}\nal quitar: {f3['modelo']} {f3['modelos']} [{def3}]", 0,
                  ["openai/gpt-oss-120b [] True · ['llama-3.3-70b-versatile', 'meta-models/muse-spark-open', 'openai/gpt-oss-120b', 'openai/gpt-oss-20b', 'qwen/qwen3-vieja', 'qwen/qwen3.8-27b'] False",
                   "groq:openai/gpt-oss-120b 6", "[400, 200] qwen/qwen3.8-27b groq:qwen/qwen3.8-27b · ['groq:qwen/qwen3.8-27b', 'groq:llama", '"defecto":"groq:qwen/qwen3.8-27b"',
                   "modelo=llama-3.3-70b-versatile", "al quitar: openai/gpt-oss-120b [] []"])
        registro.flush()
        junto = "\n".join(todo) + (casa / "salida.txt").read_text("utf-8", "replace")
        comprobar("claves del panel: quitada, deja de funcionar; y la clave no vuelve al panel ni sale en el registro", 0,
                  f"{[x['hay'] for x in json.loads(q) if x['id'] == 'openai']} {'eco' in h3} · fugas {CLAVE in junto} {'clave-equivocada-9999' in junto} {'clave-del-sistema-1234' in junto} · guardada {(casa / 'UserAndChats' / 'claves.json').read_text().strip()}", 0,
                  ["[False] False · fugas False False False · guardada {}"])
    finally:
        srv.terminate()
        try: srv.wait(20)
        except subprocess.TimeoutExpired: srv.kill()
        registro.close()
        shutil.rmtree(casa, ignore_errors=True)


def probar_nube():
    """☁️ Varias IA como si fueran una: cualquier dirección, la que está llena, la que se corta, la que no admite tanto, la que no ve…"""
    import http.client
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
    import ia_falsa
    from ia_falsa import IaFalsa, CLAVE
    ia = IaFalsa()
    ia_falsa._Manejador.nube.clear()
    visto = ia_falsa._Manejador.nube
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-nube-"))
    obra = casa / "obra"
    obra.mkdir()
    (obra / "largo.txt").write_text("línea de relleno para que ocupe\n" * 2500)
    with socket.socket() as x:
        x.bind(("127.0.0.1", 0)); puerto = x.getsockname()[1]
    env = {k: v for k, v in ENV.items() if not k.endswith("_API_KEY") and k != "HF_TOKEN"}
    env.update(CECE_HOME=str(casa / "d"), NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", CECE_PRUEBA_SIN_ESPERA="1")
    registro = open(casa / "salida.txt", "wb")
    srv = subprocess.Popen([PROGRAMA, "serve", "--port", str(puerto), "--sin-movil", "--sin-color"], env=env, stdout=registro, stderr=subprocess.STDOUT)
    token = [""]

    def pedir(metodo, ruta, cuerpo=None):
        h = http.client.HTTPConnection("127.0.0.1", puerto, timeout=120)
        try:
            h.request(metodo, ruta, json.dumps(cuerpo) if cuerpo is not None else None, {"Content-Type": "application/json", "X-Cece-Token": token[0]})
            r = h.getresponse()
            return r.status, r.read().decode("utf-8", "replace")
        except OSError as e:
            return 0, str(e)
        finally:
            h.close()

    def nueva(nombre, url=None, clave=CLAVE, **mas):
        return pedir("POST", "/api/claves", {"accion": "nueva", "nombre": nombre, "url": f"{ia.url}/nube/{nombre}/v1" if url is None else url, "clave": clave, **mas})

    def hablar(modelo, texto="hola", **mas):
        c, t = pedir("POST", "/v1/chat/completions", {"model": modelo, "messages": [{"role": "user", "content": texto}], **mas})
        try: return json.loads(t)["choices"][0]["message"]["content"]
        except Exception: return f"✗ {c} {t[:400]}"

    def charlar(**mas):  # (como el panel: los trozos, uno tras otro)
        t = pedir("POST", "/api/chat", {"mensaje": "hola", "nivel": "no", "memoria": False, "web": False, **mas})[1]
        ev = [json.loads(l[6:]) for l in t.splitlines() if l.startswith("data: {")]
        return "".join(e.get("texto", "") for e in ev if e.get("tipo") == "texto"), " | ".join(e.get("texto", "") for e in ev if e.get("tipo") in ("aviso", "error")), next((e.get("modelo") for e in ev if e.get("tipo") == "fin"), "")

    usar = lambda **x: pedir("POST", "/api/nube", {"usar": x})
    try:
        for _ in range(120):
            if pedir("GET", "/health")[0] == 200: break
            time.sleep(0.5)
        token[0] = re.search(r'const TOKEN = "([^"]+)"', pedir("GET", "/")[1]).group(1)
        sin_nada = [json.loads(pedir("GET", "/api/nube")[1])["hay"], hablar("cloud:auto")]
        malas = [nueva("mala", u)[0] for u in ("", "no es una dirección", "ftp://x/v1", "https://yo:clave@x.com/v1")]
        r_sinv, r_ab = json.loads(nueva("sinv", f"{ia.url}/nube/sinv/chat/completions")[1]), json.loads(nueva("abierta", clave="")[1])
        m1, m2 = nueva("muda"), nueva("muda", modelo="mi-modelo")
        fichas = {x["id"]: x for x in json.loads(pedir("GET", "/api/claves")[1])}
        comprobar("☁ otra IA cualquiera: su dirección (con lo que sobre o falte), sin clave, o sin lista de modelos", 0,
                  f"{sin_nada}\nmalas {malas}\n{fichas['sinv']['url']} {r_sinv['modelos']} {fichas['sinv']['modelo']} {fichas['sinv']['modelos']}\nabierta {r_ab.get('ok')} hay {fichas['abierta']['hay']} «{hablar('abierta:')}»\n"
                  f"muda {m1[0]} {m1[1][:200]} · {m2[0]} {fichas['muda']['modelo']} «{hablar('muda:')}»", 0,
                  ["[False, '✗ ", "needs an API key", "malas [400, 400, 400, 400]", "/nube/sinv/v1 3 sinv-grande-120b ['sinv-grande-120b', 'sinv-peque-8b']", "abierta True hay True «eco: abierta modelo=abierta-grande-120b",
                   "muda 400", "write the model's name", "· 200 mi-modelo «eco: muda modelo=mi-modelo"])
        for x in ("sinv", "abierta", "muda"): pedir("POST", "/api/claves", {"accion": "quitar", "proveedor": x})
        quedan = [x["id"] for x in json.loads(pedir("GET", "/api/claves")[1]) if x["propio"]]
        for n in ("cae", "mitad", "lenta", "llena", "rota"): nueva(n)
        usar(cae=False, mitad=False, lenta=False, llena=False, rota=False)
        cae, solo_llena, solo_rota = hablar("cae:"), hablar("llena:"), hablar("rota:")
        comprobar("☁ la conexión se corta: lo vuelve a intentar solo; y si no hay manera, lo dice claro", 0,
                  f"quitadas {quedan}\n{cae} · {len(visto['cae'])} intentos\n{solo_llena}\n{solo_rota} · {len(visto['rota'])} intentos", 0,
                  ["quitadas []", "eco: cae", "· 3 intentos", "llena answered 429", "keeps being cut (curl: (", "check your internet connection", "· 6 intentos"])
        mitad = hablar("mitad:")
        comprobar("☁ se corta a mitad de la respuesta: sigue por donde iba", 0, mitad + f" · {len(visto['mitad'])} peticiones", 0, ["Primera mitad de la respuesta, que se queda a medias y aquí acaba.", "· 2 peticiones"], ["medias se queda"])
        # 📏 8000 tokens por minuto: una conversación larga y una sesión con todas sus herramientas
        largo = hablar("lenta:", "palabra " * 9000)
        limites = {x["id"]: x for x in json.loads(pedir("GET", "/api/claves")[1])}["lenta"]["uso"]
        antes = len(visto["lenta"])
        t1, a1, _ = charlar(modelo="lenta:", modo="estandar", carpeta=str(obra), mensaje="mira la carpeta y dime qué hay")
        sis = ia_falsa.instrucciones(visto["lenta"][antes])  # (la última es la del título)
        pedir("POST", "/api/claves", {"accion": "poner", "proveedor": "lenta", "clave": CLAVE})  # (olvida lo aprendido)
        antes2 = len(visto["lenta"])
        t2, a2, _ = charlar(modelo="lenta:", modo="estandar", carpeta=str(obra), mensaje="lee largo.txt " + "y cuéntame " * 6000)
        comprobar("☁ el plan deja pocos tokens por minuto: se manda menos (y las herramientas, resumidas) en vez de dar error", 0,
                  f"{largo}\n{limites['limites']}\nsesión: {t1} «{a1}» en {len(visto['lenta']) - antes}… · instrucciones {len(sis)} letras · navegador {'- navegador(accion' in sis} · leer {'- leer_archivo(ruta' in sis} · aparte {'tools' in visto['lenta'][antes]}\n"
                  f"sin saberlo: {t2} «{a2}» · {[(sum(len(m['content']) for m in c['messages']) + len(json.dumps(c.get('tools') or ''))) // 4 + (c.get('max_tokens') or 0) <= 8000 for c in visto['lenta'][antes2:]]}", 0,
                  ["eco: lenta", "'tpm': 8000", "sesión: eco: lenta", "navegador True · leer True · aparte True", "sin saberlo: eco: lenta", ", True]"], ["✗", "answered 413"])
        # 🔁 El relevo
        nueva("buena"); nueva("ojos")
        usar(ojos=False)
        pedir("POST", "/api/claves", {"accion": "poner", "proveedor": "llena", "clave": CLAVE})
        t3, a3, m3 = charlar(modelo="llena:")
        t4, a4, _ = charlar(modelo="rota:")
        pedir("POST", "/api/nube", {"relevo": False})
        t5, a5, _ = charlar(modelo="rota:")
        pedir("POST", "/api/nube", {"relevo": True})
        comprobar("☁ la que elegiste no puede: contesta otra y se dice cuál (si no lo quitas)", 0, f"{t3} «{a3}» [{m3}]\n{t4} «{a4}»\nsin relevo: {t5} «{a5}»", 0,
                  ["eco: buena", "llena can't answer now (its per-minute limit): buena · buena-grande-120b answers", "[buena:buena-grande-120b (for llena:", "rota can't answer now (no connection with it)", "sin relevo:  «", "keeps being cut"])
        # ☁ Auto: la que más sabe de las que pueden, por orden; con una foto, una que vea
        usar(ojos=True, lenta=True, llena=True, rota=True)
        auto, cola = hablar("cloud:auto"), json.loads(pedir("GET", "/api/nube")[1])["cola"]
        gato = base64_png()
        foto = [{"type": "text", "text": "¿qué ves?"}, {"type": "image_url", "image_url": {"url": "data:image/png;base64," + gato}}]
        con_foto, ciega = hablar("cloud:auto", foto), hablar("buena:", foto)
        todas_mal = [usar(ojos=False, lenta=False, buena=False), hablar("cloud:auto")][1]
        ids = [x["id"] for x in json.loads(pedir("GET", "/v1/models")[1])["data"]]
        comprobar("☁ Cloud Auto: elige sola entre las que pueden, la foto va a una que ve, y a la que no ve se la cuentan", 0,
                  f"{auto}\ncola {[(x['id'], x['espera'] > 0) for x in cola]}\nfoto: {con_foto}\nciega: {ciega}\nninguna: {todas_mal}\n{'cloud:auto' in ids}", 0,
                  ["-grande-120b mensajes=1", "('buena:buena-grande-120b', False)", "foto: eco: ojos", "imagenes=1", "ciega: eco: buena", "gato=True", "ninguna: ✗", "\nTrue"], ["('rota:"])
    finally:
        srv.terminate()
        try: srv.wait(20)
        except subprocess.TimeoutExpired: srv.kill()
        registro.close()
        shutil.rmtree(casa, ignore_errors=True)


PROBAR_BAJAR = r"""param($instalador, $url, $sha, $tmp)
$ErrorActionPreference = "Stop"
$fallos = $null; $trozos = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile($instalador, [ref]$trozos, [ref]$fallos)
"sintaxis: $($fallos.Count)"
$f = $ast.FindAll({ param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq "Bajar" }, $true)[0]
Invoke-Expression $f.Extent.Text
if (-not (Get-Command curl.exe -ErrorAction SilentlyContinue)) { function curl.exe { $argumentos = $args; & curl @argumentos; $global:LASTEXITCODE = $LASTEXITCODE } }
$r = Bajar $url (Join-Path $tmp "cosa.zip") $sha
"bajado: $r $((Get-Item (Join-Path $tmp "cosa.zip")).Length)"
Remove-Item (Join-Path $tmp "cosa.zip")
$r = Bajar $url (Join-Path $tmp "cosa.zip") $sha
"otra vez: $r"
$r = Bajar "$url-no-esta" (Join-Path $tmp "otra") "" -Callado
"no esta: $r"
$r = Bajar "$url-mala" (Join-Path $tmp "mala") ("0" * 64) -Callado
"mala: $r"
"""


def probar_ayudantes(modelo=None):
    """🧰🐝🧠🔒 Con una IA por API: sus herramientas aparte (y si no las admite, en el texto), mini agentes a la vez, lo que anota sola de ti, y que lo
    hablado con un modelo de este equipo (`modelo`) no salga de él."""
    import http.client
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
    import ia_falsa
    from ia_falsa import IaFalsa, CLAVE
    ia, M = IaFalsa(), ia_falsa._Manejador
    M.nube.clear(); M.guiones.clear()
    visto = M.nube
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-ayuda-"))
    obra = casa / "obra"
    obra.mkdir()
    for n in ("uno", "dos", "tres"): (obra / f"{n}.txt").write_text(f"dato-{n}\n")
    with socket.socket() as x:
        x.bind(("127.0.0.1", 0)); puerto = x.getsockname()[1]
    env = {k: v for k, v in ENV.items() if not k.endswith("_API_KEY") and k != "HF_TOKEN"}
    env.update(CECE_HOME=str(casa / "d"), NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", CECE_PRUEBA_SIN_ESPERA="1")
    # (el modelo de este equipo: un motor de mentira que repite lo último que le llega; en Windows un script no se puede arrancar así)
    falso, reg = casa / "motor", casa / "local.txt"
    if WIN: modelo = None
    falso.write_text(f'#!/bin/sh\nexec "{sys.executable}" "{pathlib.Path(__file__).resolve().parent / "magnitude_falso.py"}" "$@"\n')
    falso.chmod(0o755)
    env.update(CECE_GIGANT=str(falso), MAGNITUDE_FALSO_REGISTRO=str(reg), GEMINI_BASE_URL=ia.url)
    registro = open(casa / "salida.txt", "wb")
    srv = subprocess.Popen([PROGRAMA, "serve", "--port", str(puerto), "--engine", "gigant-only", "--sin-movil", "--sin-color"], env=env, stdout=registro, stderr=subprocess.STDOUT)
    token = [""]

    def pedir(metodo, ruta, cuerpo=None):
        h = http.client.HTTPConnection("127.0.0.1", puerto, timeout=120)
        try:
            h.request(metodo, ruta, json.dumps(cuerpo) if cuerpo is not None else None, {"Content-Type": "application/json", "X-Cece-Token": token[0]})
            r = h.getresponse()
            return r.status, r.read().decode("utf-8", "replace")
        except OSError as e:
            return 0, str(e)
        finally:
            h.close()

    def charlar(modelo, mensaje, **mas):
        t = pedir("POST", "/api/chat", {"mensaje": mensaje, "nivel": "no", "memoria": False, "web": False, "modelo": modelo, "carpeta": str(obra), "acceso": "libre", **mas})[1]
        ev = [json.loads(l[6:]) for l in t.splitlines() if l.startswith("data: {")]
        return ev, "".join(e.get("texto", "") for e in ev if e.get("tipo") == "texto"), " | ".join(e.get("texto", "") for e in ev if e.get("tipo") in ("aviso", "error"))

    llamar = lambda herramienta, /, **a: "<tool_call>\n" + json.dumps({"name": herramienta, "arguments": a}, ensure_ascii=False) + "\n</tool_call>"
    memoria = lambda: json.loads(pedir("GET", "/api/memoria")[1])
    chat_de = lambda ev: next(e["chat"] for e in ev if e["tipo"] == "inicio")
    try:
        for _ in range(120):
            if pedir("GET", "/health")[0] == 200: break
            time.sleep(0.5)
        token[0] = re.search(r'const TOKEN = "([^"]+)"', pedir("GET", "/")[1]).group(1)
        for n in ("buena", "torpe", "sinherr"): pedir("POST", "/api/claves", {"accion": "nueva", "nombre": n, "url": f"{ia.url}/nube/{n}/v1", "clave": CLAVE})
        pedir("POST", "/api/nube", {"relevo": False})

        # 🧰 Aparte, como las pide cada una
        M.guiones["buena"] = ["Miro dos.\n" + llamar("leer_archivo", ruta="uno.txt") + llamar("leer_archivo", ruta="dos.txt"), lambda u: f"He leído: {u.strip()}", "Un título"]
        ev, dicho, mal = charlar("buena:", "lee uno y dos", modo="estandar")
        c2 = visto["buena"][1]
        roles = [x["role"] for x in c2["messages"]]
        contado = [(e["nombre"], e["args"]) for e in ev if e["tipo"] == "herramienta"]
        guardado = json.loads(pedir("GET", "/api/chats/" + chat_de(ev))[1])
        M.guiones["buena"] = ["Sigo.", "Otro título"]
        ev, d2, m2 = charlar("buena:", "sigue", modo="estandar", chat=chat_de(ev))
        comprobar("🧰 las herramientas van aparte: dos a la vez, con argumentos a trozos, y sus resultados en su sitio", 0,
                  f"{dicho} «{mal}» {contado}\n{roles} {[x.get('content') for x in c2['messages'] if x['role'] == 'tool']} en el texto {'<tool' in json.dumps(c2['messages'])}\n"
                  f"en el chat {guardado['mensajes'][1]['texto'].count('<tool_call>')} · sigue {d2} «{m2}» {[x['role'] for x in visto['buena'][-2]['messages']][:6]}", 0,
                  ["Miro dos.", "He leído: dato-dos «»", "('leer_archivo', {'ruta': 'uno.txt'}), ('leer_archivo', {'ruta': 'dos.txt'})", "['system', 'user', 'assistant', 'tool', 'tool'] ['dato-uno', 'dato-dos'] en el texto False",
                   "en el chat 2 · sigue Sigo. «» ['system', 'user', 'assistant', 'tool', 'tool', 'assistant']"])
        for n in ("torpe", "sinherr"): M.guiones[n] = [llamar("leer_archivo", ruta="tres.txt"), "Leído.", "Un título"]
        _, d1, m1 = charlar("torpe:", "lee tres", modo="estandar")
        _, d2, m2 = charlar("sinherr:", "lee tres", modo="estandar")
        comprobar("🧰 si a la empresa le sale mal la llamada, se repite; y si el modelo no las admite, van en el texto", 0,
                  f"torpe {d1} «{m1}» aparte {['tools' in c for c in visto['torpe'][:4]]}\nsinherr {d2} «{m2}» aparte {['tools' in c for c in visto['sinherr'][:3]]} resultado {'dato-tres' in str(visto['sinherr'][2]['messages'][-1])}", 0,
                  ["torpe Leído. «» aparte [True, True, True, True]", "sinherr Leído. «» aparte [True, False, False] resultado True"])

        pedir("POST", "/api/claves", {"accion": "poner", "proveedor": "google", "clave": CLAVE})
        ev, dicho, mal = charlar("google:gemini-3.1-pro-preview", "usa leer_archivo", modo="estandar")
        comprobar("🧰 Gemini: la llamada con su firma de vuelta y el resultado con su nombre", 0, f"{dicho} «{mal}»", 0, ["Voy.", "firma FIRMA-1 leer_archivo=dato-uno «»"])
        pedir("POST", "/api/claves", {"accion": "quitar", "proveedor": "google"})

        # 🐝 Mini agentes: tres a la vez, cada uno con lo suyo; no crean más ni tocan la lista
        dentro, tope, mu = [0], [0], threading.Lock()

        def guion(c):
            sis, ultimo = ia_falsa.instrucciones(c), str(c["messages"][-1]["content"])
            if "You are a helper" not in sis:
                if "Name this conversation" in ultimo: return "Un título"
                if c["messages"][-1]["role"] == "tool": return "Todo junto: " + ultimo.replace("\n", " ")
                return "Lo reparto.\n" + llamar("mini_agentes", tareas=[{"nombre": n, "tarea": f"Resume {n}.txt en {n}.md"} for n in ("uno", "dos", "tres")])
            if "- mini_agentes(" in sis or "- tareas(" in sis or "- navegador(" in sis: return "TENGO DE MÁS"
            with mu:
                dentro[0] += 1; tope[0] = max(tope[0], dentro[0])
            time.sleep(0.5)
            with mu: dentro[0] -= 1
            n = re.search(r"Resume (\w+)\.txt", next(x["content"] for x in c["messages"] if x["role"] == "user")).group(1)
            return f"Listo {n}." if c["messages"][-1]["role"] == "tool" else llamar("escribir_archivo", ruta=f"{n}.md", contenido=f"resumen de {n}")
        M.guiones["buena"] = guion
        t0 = time.time()
        ev, dicho, mal = charlar("buena:", "resume los tres archivos", modo="estandar")
        minis = [e for e in ev if e["tipo"] == "mini"]
        comprobar("🐝 mini agentes: tres a la vez, cada uno hace su parte y quien reparte lo junta", 0,
                  f"{dicho} «{mal}» a la vez {tope[0]} en {time.time() - t0:.1f} s\n{sorted(x.name + '=' + x.read_text() for x in obra.glob('*.md'))}\n{[x['nombre'] for x in minis[0]['lista']]} "
                  f"hechos {sum(e.get('estado') == 'hecho' for e in minis)} trabajan {sorted({e.get('herramienta', '') for e in minis} - {''})} permisos {sum(e['tipo'] == 'permiso' for e in ev)}", 0,
                  ["Lo reparto.", "Todo junto: [uno] Listo uno.  [dos] Listo dos.  [tres] Listo tres. «» a la vez 3", "['dos.md=resumen de dos', 'tres.md=resumen de tres', 'uno.md=resumen de uno']",
                   "['uno', 'dos', 'tres'] hechos 3 trabajan ['escribir_archivo'] permisos 0"])
        _, dicho, _ = charlar("buena:", "resume los tres archivos", modo="plan", acceso="")
        comprobar("🐝 en modo plan los ayudantes tampoco cambian nada", 0, dicho + str((visto["buena"][-2]["messages"][-1])), 0, ["Todo junto"], ["TENGO DE MÁS"])

        # 🧠 Lo que cuentas, anotado sin preguntar
        notas = "+ Se llama Ana\n+ Está haciendo un juego de naves en HTML\n+ Su clave es sk-abc123def456ghi789\n- esto no estaba"
        M.guiones["buena"] = ["Encantado, Ana.", "Un título", notas]
        antes = len(visto["buena"])
        ev, dicho, _ = charlar("buena:", "Me llamo Ana y estoy haciendo un juego de naves en HTML", modo="chat", memoria=True)
        nota = next((e["textos"] for e in ev if e["tipo"] == "nota"), None)
        van = len(visto["buena"]) - antes
        antes = len(visto["buena"])
        M.guiones["buena"] = ["París.", "Capital de Francia"]
        charlar("buena:", "¿Cuál es la capital de Francia?", modo="chat", memoria=True)
        sis, van2 = ia_falsa.instrucciones(visto["buena"][antes]), len(visto["buena"]) - antes
        M.guiones["buena"] = ["Vale.", "Un título", "+ Ana se llama\n+ Tiene una perra que se llama Luna"]
        charlar("buena:", "Mi perra se llama Luna", modo="chat", memoria=True)
        quedan = [(d["texto"], d["nube"], d["sola"]) for d in memoria()]
        pedir("POST", "/api/memoria", {"olvidar": "Se llama Ana"})
        pedir("POST", "/api/config", {"clave": "notas", "valor": "no"})
        antes = len(visto["buena"])
        M.guiones["buena"] = ["Vale.", "Un título", "+ No debería estar"]
        charlar("buena:", "Mi color favorito es el azul", modo="chat", memoria=True)
        sis3, van3 = ia_falsa.instrucciones(visto["buena"][antes]), len(visto["buena"]) - antes
        pedir("POST", "/api/config", {"clave": "notas", "valor": ""})
        comprobar("🧠 anota sola lo que cuentas (ni claves ni repetido), lo sabe en otro chat, y se borra y se apaga", 0,
                  f"{dicho} nota {nota} en {van} peticiones · una pregunta suelta {van2} · lo sabe {'- Se llama Ana' in sis and 'juego de naves' in sis}\nquedan {quedan}\napagado {van3} · olvidado {'Se llama Ana' not in sis3 and 'Luna' in sis3}", 0,
                  ["nota ['Se llama Ana', 'Está haciendo un juego de naves en HTML'] en 3 peticiones · una pregunta suelta 2 · lo sabe True",
                   "quedan [('Se llama Ana', True, True), ('Está haciendo un juego de naves en HTML', True, True), ('Tiene una perra que se llama Luna', True, True)]", "apagado 2 · olvidado True"])

        # 🔒 Lo hablado con un modelo de este equipo se queda en él
        if modelo:
            M.guiones["buena"] = lambda c: "Un título" if "Name this conversation" in str(c["messages"][-1]["content"]) else "NONE" if "long-term memory" in str(c["messages"][-1]["content"]) else "Contesto yo."
            visto["buena"].clear()
            f = casa / "d" / "UserAndChats" / "memoria.json"
            j = json.loads(f.read_text(encoding="utf-8")); j["datos"].append({"texto": "NOTA-DE-CASA", "fecha": "2026-12-26"}); f.write_text(json.dumps(j), encoding="utf-8")
            pedir("POST", "/api/claves", {"accion": "nueva", "nombre": "ojos", "url": f"{ia.url}/nube/ojos/v1", "clave": CLAVE})
            png_prueba(casa / "foto.png")
            foto = "data:image/png;base64," + __import__("base64").b64encode((casa / "foto.png").read_bytes()).decode()
            ev, _, mal1 = charlar(str(modelo), "SECRETO-LOCAL uno: mi plan", modo="chat", memoria=True, imagenes=[foto])
            cid = chat_de(ev)
            aqui = reg.read_text(encoding="utf-8")
            ev, d2, avisos = charlar("buena:", "y ahora qué", modo="chat", memoria=True, chat=cid)
            ev, d3, _ = charlar("buena:", "sigue tú", modo="chat", memoria=True, chat=cid)
            marcas = [x.get("local", False) for x in json.loads(pedir("GET", "/api/chats/" + cid)[1])["mensajes"]]
            M.guiones["buena"] = [llamar("buscar_chats", texto="SECRETO-LOCAL"), "Nada.", "Un título"]
            charlar("buena:", "busca lo que hablamos del plan", modo="estandar", memoria=True)
            _, _, mal2 = charlar("modelo-que-ya-no-esta", "SECRETO-LOCAL dos", modo="chat")
            todo = json.dumps(visto["buena"], ensure_ascii=False)
            van = sum(map(len, visto.values()))
            ev, d4, _ = charlar(str(modelo), "DI «" + llamar("mini_agentes", tareas=[{"nombre": n, "tarea": f"DI «{n} hecho»"} for n in ("a", "b")]) + "»", modo="estandar")
            minis = [e for e in ev if e["tipo"] == "mini"]
            comprobar("🐝🔒 los ayudantes de un modelo de este equipo trabajan en este equipo, por turnos", 0,
                      f"trae {[e.get('que') for e in minis if e.get('estado') == 'hecho']} · {minis[0].get('juntos') if minis else '-'} a la vez · a la nube {sum(map(len, visto.values())) - van}", 0,
                      ["trae ['a hecho', 'b hecho'] · 1 a la vez · a la nube 0"])
            comprobar("🔒 lo hablado con un modelo de este equipo (y lo que anotó) no llega a ninguna empresa", 0,
                      f"local «{mal1}» la sabe {'NOTA-DE-CASA' in aqui} y también lo demás {'Luna' in aqui} · marcas {marcas}\n{d2} «{avisos}» {d3}\nsale {'SECRETO-LOCAL uno' in todo} {'NOTA-DE-CASA' in todo} {'SECRETO-LOCAL dos' in todo} · la foto {len(visto.get('ojos', []))} · busca {[m['content'] for c in visto['buena'] for m in c['messages'] if m['role'] == 'tool']}\n{mal2}", 0,
                      ["local «» la sabe True y también lo demás True · marcas [True, True, False, False, False, False]", "Contesto yo. «🔒 What you talked about with the model of this computer stays here: buena starts from this message» Contesto yo.",
                       "sale False False False · la foto 0 · busca ['Nothing found.']"])
    finally:
        srv.terminate()
        try: srv.wait(20)
        except Exception: srv.kill()
        registro.close()
        if fallos: print((casa / "salida.txt").read_text(errors="replace")[-3000:])
        shutil.rmtree(casa, ignore_errors=True)


def probar_descarga_instalador():
    """⬇ El instalador de Windows con una red que se corta: sigue por donde iba, sin asustar, y lo bajado vale para la próxima vez."""
    import hashlib
    ps = shutil.which("powershell") or shutil.which("pwsh")
    if not ps or not shutil.which("curl"):
        return
    datos, pedidos = os.urandom(2_500_000), []

    class S(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def do_GET(self):
            if "no-esta" in self.path: return self.send_error(404)
            r = self.headers.get("Range")
            i = int(r.split("=")[1].split("-")[0]) if r else 0
            pedidos.append(i)
            self.send_response(206 if r else 200)
            if r: self.send_header("Content-Range", f"bytes {i}-{len(datos) - 1}/{len(datos)}")
            self.send_header("Content-Length", str(len(datos) - i))
            self.end_headers()
            try:
                if len(pedidos) <= 2:  # (se corta a mitad)
                    self.wfile.write(datos[i:i + 900_000]); self.wfile.flush(); time.sleep(0.2)
                    self.connection.close()
                else: self.wfile.write(datos[i:])
            except OSError: pass
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), S)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-baja-"))
    (casa / "p.ps1").write_text(PROBAR_BAJAR, encoding="utf-8-sig")
    try:
        r = subprocess.run([ps, "-NoProfile", *(["-ExecutionPolicy", "Bypass"] if WIN else []), "-File", str(casa / "p.ps1"), str(pathlib.Path(__file__).resolve().parent.parent / "instalar-web.ps1"),
                            f"http://127.0.0.1:{srv.server_address[1]}/cosa", hashlib.sha256(datos).hexdigest(), str(casa)],
                           env=dict(os.environ, NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", DOTNET_SYSTEM_GLOBALIZATION_INVARIANT="1"), capture_output=True, timeout=180)
        s = r.stdout.decode("utf-8", "replace").replace("\r\n", "\n")
        comprobar("⬇ instalador: la descarga cortada sigue sola, y lo bajado sirve para la próxima vez", r.returncode, s + r.stderr.decode("utf-8", "replace")[-800:] + f"\npeticiones {len(pedidos)} · seguidas {len(pedidos) > 2 and 0 < pedidos[1] < pedidos[2]}", 0,
                  ["sintaxis: 0", f"bajado: True {len(datos)}", "otra vez: True", "no esta: False", "mala: False", "peticiones 4 · seguidas True"], ["There's no Internet"])
    finally:
        srv.shutdown()
        shutil.rmtree(casa, ignore_errors=True)


def probar_nvrtc(modelo):
    """🟩 Con una NVIDIA y sin su biblioteca, Cece la consigue (una vez), la comprueba y se la pasa a su motor; si no puede, sigue igual."""
    import functools, hashlib, zipfile
    if platform.system() != "Linux" or platform.machine() not in ("x86_64", "AMD64"):
        return
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-nvrtc-"))
    web, datos = casa / "web", casa / "d"
    web.mkdir()
    de = {"nvidia/cuda_nvrtc/lib/libnvrtc-builtins.so.12.9": b"piezas " * 9000, "nvidia/cuda_nvrtc/lib/libnvrtc.so.12": os.urandom(200000),
          "nvidia_cuda_nvrtc_cu12-12.9.86.dist-info/licenses/License.txt": b"licencia"}
    with zipfile.ZipFile(web / "nvrtc.whl", "w", zipfile.ZIP_DEFLATED) as z:
        for n, d in de.items(): z.writestr(n, d)
    suma = hashlib.sha256((web / "nvrtc.whl").read_bytes()).hexdigest()

    class Callado(http.server.SimpleHTTPRequestHandler):
        def log_message(self, *a): pass
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(Callado, directory=str(web)))
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    falso, reg = casa / "gigant", casa / "reg.txt"
    falso.write_text(f'#!/bin/sh\nexec "{sys.executable}" "{pathlib.Path(__file__).resolve().parent / "magnitude_falso.py"}" "$@"\n')
    falso.chmod(0o755)
    env = {k: v for k, v in ENV.items() if k != "SEISMIC_NVRTC_DIRECTORY"}
    env.update(CECE_HOME=str(datos), CECE_GIGANT=str(falso), MAGNITUDE_FALSO_REGISTRO=str(reg), CECE_PRUEBA_GPU="8000", NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", CECE_PRUEBA_SIN_ESPERA="1")
    hablar = lambda s: correr([PROGRAMA, "chat", str(modelo), "--engine", "gigant-only", "--think", "no", "--sin-revisar", "--sin-plugins", "--sin-memoria", "--max", "8", "--sin-color"], entrada="hola\n",
                              env=dict(env, CECE_PRUEBA_NVRTC=f"http://127.0.0.1:{srv.server_address[1]}/{s}"), timeout=300)
    carpeta = lambda: json.loads([l for l in reg.read_text().splitlines() if '"arranque"' in l][-1])["nvrtc"]
    try:
        c1, s1 = hablar(f"nvrtc.whl|{'0' * 64}")
        d1 = carpeta()
        (datos / "perfiles" / "nvrtc.txt").unlink()
        c2, s2 = hablar(f"nvrtc.whl|{suma}")
        r = datos / "runtime"
        bien = r.is_dir() and (r / "libnvrtc.so.12").read_bytes() == de["nvidia/cuda_nvrtc/lib/libnvrtc.so.12"] and (r / "NVRTC-LICENSE.txt").read_bytes() == b"licencia" and (r / "libnvrtc-builtins.so.12.9").stat().st_size == 63000
        c3, s3 = hablar("no-esta|x")
        comprobar("🟩 la biblioteca de NVIDIA: se baja una vez, comprobada; estropeada no vale, y sin ella sigue", c1 or c2 or c3,
                  f"estropeada: {'damaged' in s1} sigue {'magnitude: hola' in s1} [{d1}]\nbuena: {'goes with CUDA' in s2} {bien} [{carpeta() == str(r)}] {sorted(x.name for x in r.iterdir())}\notra vez no se baja: {'Getting NVIDIA' not in s3} {'magnitude: hola' in s3}", 0,
                  ["estropeada: True sigue True []", "buena: True True [True] ['NVRTC-LICENSE.txt', 'libnvrtc-builtins.so.12.9', 'libnvrtc.so.12']", "otra vez no se baja: True True"])
    finally:
        srv.shutdown()
        shutil.rmtree(casa, ignore_errors=True)


def probar_manos():
    """🖐 Una sesión normal usa el navegador (busca, abre un resultado en otra pestaña, rellena, contesta a un aviso) y una aplicación."""
    import http.client, random
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
    import ia_falsa
    from ia_falsa import IaFalsa, CLAVE
    chrome = next((c for c in ("google-chrome", "google-chrome-stable", "chromium", "chromium-browser") if shutil.which(c)), None)
    if WIN or MAC or not chrome:
        print("(las manos de las sesiones se prueban en Linux con Chrome)")
        return
    paginas = {"/buscar": """<meta charset=utf-8><title>Buscador</title><h1>Resultados</h1><a href="/tienda" target="_blank">La tienda de Cece</a> <a href="/otra">Otra cosa</a>""",
               "/tienda": """<meta charset=utf-8><title>La tienda</title><h1>Pedidos</h1><label>Nombre <input id=n placeholder="Tu nombre"></label>
<select id=t aria-label="Talla"><option value=s>Pequeña</option><option value=g>Grande</option></select><caja-sombra></caja-sombra><p id=r>Nada aún</p>
<script>customElements.define('caja-sombra', class extends HTMLElement { constructor() { super(); this.attachShadow({mode: 'open'}).innerHTML = '<button>Reservar</button>';
 this.shadowRoot.querySelector('button').onclick = () => { if (confirm('¿Lo reservo?')) r.textContent = 'Reservado para ' + n.value + ' talla ' + t.value; }; } })</script>"""}
    visitas = []

    class Web(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def do_GET(self):
            visitas.append(self.path)
            b = paginas.get(self.path.split("?")[0], "<title>nada</title>nada").encode()
            self.send_response(200); self.send_header("Content-Type", "text/html; charset=utf-8"); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)

    web = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Web)
    threading.Thread(target=web.serve_forever, daemon=True).start()
    base = f"http://127.0.0.1:{web.server_address[1]}"
    ia = IaFalsa()
    ia_falsa._Manejador.nube.clear()
    visto = ia_falsa._Manejador.nube
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-manos-"))
    obra = casa / "obra"
    obra.mkdir()
    with socket.socket() as x:
        x.bind(("127.0.0.1", 0)); puerto = x.getsockname()[1]
    env = dict(ENV, CECE_HOME=str(casa / "d"), NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", CECE_BUSCADOR_WEB=base + "/buscar?q=", CECE_NAVEGADOR_OCULTO="1", CECE_PRUEBA_SIN_ESPERA="1")
    xvfb = None
    if shutil.which("Xvfb") and shutil.which("xmessage") and shutil.which("tesseract"):
        pantalla = f":{random.randint(200, 900)}"
        xvfb = subprocess.Popen(["Xvfb", pantalla, "-screen", "0", "1280x800x24"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1)
        env["DISPLAY"] = pantalla
        env.pop("WAYLAND_DISPLAY", None)
    registro = open(casa / "salida.txt", "wb")
    srv = subprocess.Popen([PROGRAMA, "serve", "--port", str(puerto), "--sin-movil", "--sin-color"], env=env, stdout=registro, stderr=subprocess.STDOUT)
    token, creados, ultimo = [""], [], [""]

    def pedir(metodo, ruta, cuerpo=None):
        h = http.client.HTTPConnection("127.0.0.1", puerto, timeout=180)
        try:
            h.request(metodo, ruta, json.dumps(cuerpo) if cuerpo is not None else None, {"Content-Type": "application/json", "X-Cece-Token": token[0]})
            r = h.getresponse()
            return r.status, r.read().decode("utf-8", "replace")
        except OSError as e:
            return 0, str(e)
        finally:
            h.close()

    def charlar(deja=True, **mas):
        """Como el panel: contesta a los permisos según llegan.  Devuelve lo que hizo, lo que se preguntó y lo que dijo."""
        h = http.client.HTTPConnection("127.0.0.1", puerto, timeout=180)
        h.request("POST", "/api/chat", json.dumps({"nivel": "no", "memoria": False, "web": False, "modelo": "buena:", "carpeta": str(obra), **mas}), {"Content-Type": "application/json", "X-Cece-Token": token[0]})
        r, hechos, permisos, dicho = h.getresponse(), [], [], ""
        while True:
            l = r.readline()
            if not l: break
            if not l.startswith(b"data: {"): continue
            e = json.loads(l[6:])
            if e["tipo"] == "permiso":
                permisos.append(f"{e['nombre']}:{e['args'].get('accion', '')}")
                pedir("POST", "/api/permiso", {"id": e["id"], "si": deja})
            elif e["tipo"] == "resultado": hechos.append(e["texto"])
            elif e["tipo"] == "hecho": creados.append(e)
            elif e["tipo"] == "fin": ultimo[0] = e["chat"]
            elif e["tipo"] == "texto": dicho += e["texto"]
            elif e["tipo"] == "error": dicho += "✗ " + e["texto"]
        h.close()
        return hechos, permisos, dicho

    llamar = lambda herramienta, /, **a: "<tool_call>\n" + json.dumps({"name": herramienta, "arguments": a}) + "\n</tool_call>"
    try:
        for _ in range(120):
            if pedir("GET", "/health")[0] == 200: break
            time.sleep(0.5)
        token[0] = re.search(r'const TOKEN = "([^"]+)"', pedir("GET", "/")[1]).group(1)
        pedir("POST", "/api/claves", {"accion": "nueva", "nombre": "buena", "url": f"{ia.url}/nube/buena/v1", "clave": CLAVE})
        guion = lambda *l: ia_falsa._Manejador.guiones.__setitem__("buena", list(l) + ["Un título"])
        numero = lambda ultimo, que: int(re.search(r"\[(\d+)\] [^\n]*" + re.escape(que), ultimo).group(1))
        guion(llamar("navegador", accion="abrir", url="la tienda de cece"), lambda u: llamar("navegador", accion="pulsar", n=numero(u, "La tienda de Cece")),
              lambda u: llamar("navegador", accion="escribir", n=numero(u, "Tu nombre"), texto="Ana"), lambda u: llamar("navegador", action="select", n=numero(u, "Talla"), texto="grande"),
              lambda u: llamar("navegador", action="click", n=numero(u, "Reservar")), "Hecho: reservado.")
        hechos, permisos, dicho = charlar(mensaje="Abre el buscador, busca la tienda de cece y reserva una talla grande para Ana", modo="estandar", acceso="preguntar")
        sis = ia_falsa.instrucciones(visto["buena"][0])
        comprobar("🖐 una sesión normal abre el buscador, entra en un resultado, rellena y pulsa (y pregunta antes de tocar)", 0,
                  "\n".join(cortar_t(h, 420) for h in hechos) + f"\npermisos {permisos}\n{visitas}\n{dicho}\nmanos {'opens a real browser window' in sis} · repetidos {'plugin_chrome_abrir' in sis}", 0,
                  ["Opened http://127.0.0.1", "La tienda de Cece", "It opened in a new tab", "Typed «Ana»", "Chose «grande»", "The page showed a message (confirm): «¿Lo reservo?» — accepted", "Reservado para Ana talla g",
                   "permisos ['navegador:pulsar', 'navegador:escribir', 'navegador:escribir', 'navegador:pulsar']", "/buscar?q=la+tienda+de+cece", "Hecho: reservado.", "manos True · repetidos False"])
        guion(llamar("navegador", accion="pulsar", elemento="Otra cosa"), "No lo has permitido.")
        _, p2, d2 = charlar(deja=False, mensaje="abre el navegador y pulsa en otra cosa", modo="chat", web=True)
        guion("Sin más.")
        charlar(mensaje="hola, ¿qué tal?", modo="chat", web=True)
        s3 = "".join(ia_falsa.instrucciones(x) for x in visto["buena"][-2:])
        guion("Miro.")
        antes = len(visto["buena"])
        charlar(mensaje="abre el navegador", modo="estandar", acceso="leer")
        s4 = ia_falsa.instrucciones(visto["buena"][antes])
        # 🛡 Lo que llega de fuera sin permiso para controlar el PC (así lo manda el servidor del móvil), aunque lo pida.
        antes = len(visto["buena"])
        guion(llamar("navegador", accion="abrir", url="la cartera"), "No puedo.")
        h5, p5, _ = charlar(mensaje="abre el navegador, busca la cartera y mira la pantalla", modo="chat", web=True, sin_herramientas=True)
        s5 = str(visto["buena"][antes:])
        comprobar("🖐 en una charla, solo si lo pides; si no lo permites, no lo hace; y «solo mirar» no tiene manos", 0,
                  f"{p2} {d2} · no permitido {'didn' in str(visto['buena'][-1]) or any('allow' in str(c) for c in visto['buena'])} · sin pedirlo {'opens a real browser window' in s3} · leer {'opens a real browser window' in s4} · fuera {'opens a real browser window' in s5} {p5} {any('cartera' in v for v in visitas)}", 0,
                  ["['navegador:pulsar'] No lo has permitido.", "no permitido True · sin pedirlo False · leer False · fuera False [] False"])
        # 🎁 Crear cosas: una imagen, una página y un .zip con las dos.  Salen en el chat (también al volver a abrirlo) y se descargan; sin la galleta del panel, no.
        guion(llamar("generar", tipo="imagen", svg='<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><rect width="10" height="10" fill="#f00"/></svg>', ancho=64, alto=64, archivo="sol.png"),
              llamar("escribir_archivo", ruta="web/index.html", contenido="<h1>Hola</h1>"), llamar("comprimir", accion="crear", salida="todo.zip", rutas=["sol.png", "web"]), "Listo.")
        hechos, permisos, dicho = charlar(mensaje="hazme un dibujo de un sol, una web y mételo en un zip", modo="estandar", acceso="preguntar")
        def archivo(id_, galleta=True, mas=""):
            h = http.client.HTTPConnection("127.0.0.1", puerto, timeout=30)
            h.request("GET", "/movil/hecho/" + id_ + mas, headers={"Cookie": cookie} if galleta else {})
            r = h.getresponse()
            return r.status, r.read(), r.getheader("Content-Disposition") or "", r.getheader("Content-Type") or ""
        h = http.client.HTTPConnection("127.0.0.1", puerto, timeout=30)
        h.request("GET", "/")
        r = h.getresponse(); r.read()
        cookie = (r.getheader("Set-Cookie") or "").split(";")[0]
        bajados = {x["nombre"]: archivo(x["id"]) for x in creados}
        import io, zipfile
        try: dentro = sorted(zipfile.ZipFile(io.BytesIO(bajados["todo.zip"][1])).namelist())
        except Exception as e: dentro = repr(e)
        vuelto = json.loads(pedir("GET", "/api/chats/" + ultimo[0])[1]).get("hechos", [])
        comprobar("🎁 crea una imagen, una página y un .zip: salen en el chat, se ven y se descargan", 0,
                  "\n".join(cortar_t(x, 300) for x in hechos) + f"\npermisos {permisos} {dicho}\ncreados {[(x['nombre'], x['clase']) for x in creados]}\n"
                  f"png {bajados.get('sol.png', (0, b''))[1][:4]} {bajados.get('sol.png', (0, 0, 0, ''))[2:]} zip {dentro} página {bajados.get('index.html', (0, 0, ''))[2]}\n"
                  f"sin galleta {[archivo(x['id'], False)[0] for x in creados]} otro {archivo('a' * 20)[0]} al volver {[x['nombre'] for x in vuelto] == [x['nombre'] for x in creados]}", 0,
                  ["permisos ['generar:', 'escribir_archivo:', 'comprimir:crear'] Listo.", "creados [('sol.png', 'foto'), ('index.html', 'archivo'), ('todo.zip', 'archivo')]", "png b'\\x89PNG' ('', 'image/png')",
                   "zip ['sol.png', 'web/', 'web/index.html'] página attachment", "sin galleta [403, 403, 403] otro 404 al volver True"])
        creados.clear()
        guion(llamar("comprimir", accion="crear", salida="no.zip", rutas=["sol.png"]), "Vale.")
        hechos, _, _ = charlar(deja=False, mensaje="haz un zip", modo="estandar", acceso="preguntar")
        guion(llamar("comprimir", accion="crear", salida="no2.zip", rutas=["sol.png"]), "Vale.")
        charlar(mensaje="haz un zip", modo="estandar", acceso="leer")
        comprobar("🎁 …y si no lo permites, o la sesión solo mira, no crea nada", 0, f"{hechos}\n{creados} {(obra / 'no.zip').exists()} {(obra / 'no2.zip').exists()}", 0, ["didn't allow", "[] False False"])
        if xvfb:
            sitio = {}
            def boton(u):
                m = re.search(r"«?Aceptar»?[^\n]*?\((\d+),\s*(\d+)\)", u)
                sitio["u"] = u
                return llamar("raton", accion="clic", x=int(m.group(1)), y=int(m.group(2))) if m else "no lo veo"
            guion(llamar("terminal", orden=f"xmessage -center -fn 10x20 -buttons Aceptar:7 'Pulsa el boton' ; echo salio $? > {obra}/fin.txt", segundo_plano=True), llamar("esperar", segundos=2),
                  llamar("leer_pantalla"), boton, llamar("esperar", segundos=1), "Probada.")
            hechos, permisos, dicho = charlar(mensaje="abre la app y pruébala", modo="estandar", acceso="libre")
            fin = (obra / "fin.txt").read_text() if (obra / "fin.txt").exists() else "(no se cerró)"
            comprobar("🖐 …y una aplicación: la abre, lee la pantalla, pulsa su botón y ve lo que pasa", 0, "\n".join(cortar_t(h, 500) for h in hechos) + f"\npermisos {permisos} · {dicho}\n{fin}", 0,
                      ["Aceptar", "permisos [] · Probada.", "salio 7"], opcional="Aceptar" not in "".join(hechos))
    finally:
        srv.terminate()
        try: srv.wait(20)
        except subprocess.TimeoutExpired: srv.kill()
        subprocess.run(["pkill", "-f", str(casa)], capture_output=True)  # (su navegador)
        if xvfb: xvfb.terminate()
        web.shutdown()
        registro.close()
        shutil.rmtree(casa, ignore_errors=True)


def cortar_t(t, n):
    return t if len(t) <= n else t[:n] + "…"


def base64_png():
    """Una imagen de 40 × 30 de un solo color, en base64."""
    import base64, struct, zlib
    trozo = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    return base64.b64encode(b"\x89PNG\r\n\x1a\n" + trozo(b"IHDR", struct.pack(">IIBBBBB", 40, 30, 8, 2, 0, 0, 0)) + trozo(b"IDAT", zlib.compress((b"\0" + b"\x20\x90\x60" * 40) * 30)) + trozo(b"IEND", b"")).decode()


def probar_videos(modelo_ojos=None):
    """🎬 Los vídeos: en trozos desde el panel, por la API, en una sesión y en la terminal.  Lo que llega al modelo se mira de verdad."""
    import base64, http.client
    ff = shutil.which("ffmpeg")
    if not ff:
        print("(sin ffmpeg: los vídeos no se prueban)")
        return
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-video-"))
    obra = casa / "obra"
    obra.mkdir()
    hacer = lambda *a: subprocess.run([ff, "-hide_banner", "-loglevel", "error", "-y", *map(str, a)], check=True, timeout=120)
    # 12 segundos: rojo, verde y azul, cuatro de cada (con ruido, para que pese más de un trozo), y sonido.
    colores = ";".join(f"color=c={c}:s=640x360:r=10:d=4[{c}]" for c in ("red", "lime", "blue"))
    hacer("-filter_complex", colores + ";[red][lime][blue]concat=n=3:v=1,noise=alls=12:allf=t[v]", "-f", "lavfi", "-i", "sine=d=12", "-map", "[v]", "-map", "0:a", "-c:v", "mpeg4", "-q:v", "2", "-c:a", "aac", obra / "tres colores.mp4")
    hacer("-f", "lavfi", "-i", "color=c=blue:s=300x200:d=0.1", "-frames:v", "1", obra / "foto.png")
    hacer("-f", "lavfi", "-i", "sine=d=1", obra / "solo sonido.mkv")
    (obra / "notas.txt").write_text("hola")
    (casa / "fuera.png").write_bytes((obra / "foto.png").read_bytes())
    video = (obra / "tres colores.mp4").read_bytes()
    ia = ModeloGuion()
    with socket.socket() as x:
        x.bind(("127.0.0.1", 0)); p_api = x.getsockname()[1]
    env = dict(ENV, CECE_HOME=str(casa / "d"), OPENAI_API_KEY="clave-de-prueba", OPENAI_BASE_URL=ia.url, DEEPSEEK_API_KEY="clave-de-prueba", DEEPSEEK_BASE_URL=ia.url, NO_PROXY="127.0.0.1", no_proxy="127.0.0.1")
    if modelo_ojos:  # (uno instalado que ve, para describírselo al que no)
        d = casa / "d" / "Modelos" / "con-ojos"
        d.mkdir(parents=True)
        for f in modelo_ojos: shutil.copy(f, d)
    srv = subprocess.Popen([PROGRAMA, "serve", "openai:m", "--port", str(p_api), "--sin-movil", "--sin-color"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
    token = [""]

    def pedir(metodo, ruta, cuerpo=None, tipo="application/json"):
        h = http.client.HTTPConnection("127.0.0.1", p_api, timeout=300)
        try:
            h.request(metodo, ruta, cuerpo if isinstance(cuerpo, bytes) else json.dumps(cuerpo) if cuerpo is not None else None, {"Content-Type": tipo, "X-Cece-Token": token[0]})
            r = h.getresponse()
            return r.status, r.read().decode("utf-8", "replace")
        except OSError as e:
            return 0, str(e)
        finally:
            h.close()

    def subir(datos, nombre, trozo=4 << 20, salto=0):
        num, r = "", (0, "")
        for d in range(0, len(datos), trozo):
            r = pedir("POST", "/api/adjuntos/subir?" + urllib.parse.urlencode({"id": num, "desde": d + (salto if d else 0), "total": len(datos), "nombre": nombre}), datos[d:d + trozo], "application/octet-stream")
            if r[0] != 200: return r
            num = json.loads(r[1])["id"]
        return r

    def visto(i=-1):
        """Lo que le llegó al modelo en su último mensaje: el texto y, de cada lámina, el color de cada fotograma."""
        c = [x for x in ia.vistas[i]["messages"] if x["role"] == "user"][-1]["content"]
        if isinstance(c, str): return c, []
        laminas = []
        for x in c:
            if x["type"] != "image_url": continue
            r = subprocess.run([ff, "-hide_banner", "-loglevel", "error", "-i", "-", "-vf", "format=gbrp,scale=2:2:flags=area", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"], input=base64.b64decode(x["image_url"]["url"].split(",", 1)[1]), capture_output=True, timeout=60).stdout
            laminas.append("".join("RVA"[max(range(3), key=lambda k: r[p * 3 + k])] for p in range(4)) if len(r) == 12 else "?")
        return "\n".join(x["text"] for x in c if x["type"] == "text"), laminas

    chat = lambda **m: pedir("POST", "/api/chat", {"mensaje": "que pasa", "modelo": "openai:gpt-5.5", "web": False, "memoria": False, **m})[1]
    try:
        for _ in range(120):
            if pedir("GET", "/health")[0] == 200: break
            time.sleep(0.5)
        token[0] = re.search(r'const TOKEN = "([^"]+)"', pedir("GET", "/")[1]).group(1)
        trozo = max(1000, len(video) // 3)
        s1, r1 = subir(video, "tres colores.mp4", trozo)
        j1 = json.loads(r1) if s1 == 200 else {}
        malos = [subir(video, "x.mp4", trozo, salto=5)[0], subir(b"\0\1\2" * 999, "x.mp4")[0], subir((obra / "solo sonido.mkv").read_bytes(), "s.mkv"), pedir("POST", "/api/adjuntos/subir?id=../../x&desde=0&total=3", b"abc", "application/octet-stream")[0],
                 pedir("POST", "/api/adjuntos/subir?desde=0&total=3", b"abc", "text/plain")[0]]
        ia.vistas, ia.guion = [], ["Un vídeo de colores."]
        fin = chat(subidos=[j1.get("id", "")])
        t, l = visto()
        resto = [f.name for f in (casa / "d" / "UserAndChats" / "adjuntos").iterdir() if not f.name.startswith("img-")]
        titulo = json.loads(pedir("GET", "/api/chats")[1])[0]["titulo"]
        comprobar("vídeo: subido en trozos, el modelo ve sus fotogramas en orden y sabe el minuto", 0, f"{s1} {j1.get('resumen')} {len(j1.get('imagenes', []))} · malos {malos}\n{l}\n{t}\nquedan {resto} · título «{titulo}» · {fin[-200:]}", 0,
                  ["200 🎬 tres colores.mp4 (0:12, 8 frames) 2", "malos [409, 422, (422,", "only sound", ", 400, 415]", "['RRRV', 'VAAA']", "0:12 · 640x360 · it has sound, which you can't hear", "Picture 1: 0:00.7 · 0:02.2 · 0:03.7 · 0:05.2",
                   "Picture 2: 0:06.7", "que pasa", "quedan []", "título «Arreglo de la suma en Python»"])
        # 🧭 En una sesión: mira un vídeo y una foto de su carpeta (y no lo de fuera); de cerca, solo un trozo.
        ia.vistas, ia.guion = [], [[("ver_archivo", {"ruta": "tres colores.mp4", "desde": 8.5, "hasta": 11})], [("ver_archivo", {"ruta": "foto.png"})], [("ver_archivo", {"ruta": "../fuera.png"})], [("ver_archivo", {"ruta": "notas.txt"})], "Visto."]
        fin = chat(modo="estandar", carpeta=str(obra), acceso="leer")
        v = [visto(i) for i in range(1, len(ia.vistas))]
        comprobar("sesión: ver_archivo enseña vídeos y fotos de la carpeta", 0, "\n".join(f"{b} {a[:420]}" for a, b in v) + "\n" + fin[-600:], 0,
                  ["['AAAA'] ", "only from 0:08.5 to 0:11.0", "['AAAA'] <tool_response>\nHere's the image", "[] <tool_response>\nERROR: that path is outside", "It isn't an image or a video: read it with leer_archivo", "Visto."])
        # 🔌 Por la API, como otros programas; y un modelo que no ve (con uno instalado que sí, se lo describe).
        ia.vistas, ia.guion = [], ["ok"]
        parte = {"type": "video_url", "video_url": {"url": "data:video/mp4;base64," + base64.b64encode(video).decode()}}
        s = pedir("POST", "/v1/chat/completions", {"model": "openai:gpt-5.5", "messages": [{"role": "user", "content": [{"type": "text", "text": "mira"}, parte]}]})[0]
        t, l = visto()
        ia.vistas, ia.guion = [], ["ok"]
        s2 = pedir("POST", "/v1/chat/completions", {"model": "deepseek:deepseek-v4-pro", "messages": [{"role": "user", "content": [{"type": "text", "text": "mira"}, parte]}]})[0]
        t2, l2 = visto()
        comprobar("vídeo por la API, y para un modelo que no ve", 0, f"{s} {l} {t[:120]}\n{s2} {l2} {re.findall(r'.👁[^:]*:', t2)} {t2[-120:]}", 0,
                  ["200 ['RRRV', 'VAAA'] mira", "🎬 Video «video»", "200 [] "] + (["The image, described by prueba-moe"] if modelo_ojos else ["this model can't see images"]))
        c, s = correr([PROGRAMA, "chat", "openai:gpt-5.5", "--sin-color"], entrada=f'/video "{obra / "tres colores.mp4"}" que se ve\n/salir\n', timeout=120, env=env)
        ia.guion = []
        c2, s2 = correr([PROGRAMA, "chat", "openai:gpt-5.5", "--sin-color"], entrada=f'/video "{obra / "solo sonido.mkv"}"\n/salir\n', timeout=120, env=env)
        c3, s3 = (0, "needs ffmpeg") if WIN else correr([PROGRAMA, "chat", "openai:gpt-5.5", "--sin-color"], entrada=f'/video "{obra / "tres colores.mp4"}"\n/salir\n', timeout=120, env=dict(env, PATH="/nada"))
        comprobar("vídeo en la terminal; uno sin imagen y sin ffmpeg, dicho claro", c or c2 or c3, s[-700:] + s2[-500:] + s3[-500:], 0, ["🎬 tres colores.mp4 (0:12, 8 frames)", "it has no picture, only sound", "needs ffmpeg"])
    finally:
        srv.terminate()
        try: srv.wait(20)
        except subprocess.TimeoutExpired: srv.kill()
        ia.web.shutdown()
        shutil.rmtree(casa, ignore_errors=True)


def probar_fast(modelo):
    """🏁 Fast Motor, dentro de Cece Gigant Model Motor, con un MoE diminuto y la CPU (aquí no hay gráfica): escribe lo mismo que el
    motor propio, por el chat y por el servidor; auto y gigant lo eligen cuando toca y se quedan con lo más rápido; si no puede, sigue otro."""
    import urllib.error, urllib.request
    exe = pathlib.Path(PROGRAMA).with_name("cece-gigant" + (".exe" if os.name == "nt" else ""))
    falta = f"falta {exe}" if not exe.is_file() else f"falta {modelo}" if not pathlib.Path(modelo).is_file() else ""
    if not falta:
        r = subprocess.run([str(exe), "fast", "--version"], capture_output=True, text=True, timeout=60)
        if "cece-fast" not in r.stdout: falta = "este cece-gigant no lo lleva dentro"
    if falta:
        print(f"Fast Motor: sin probar ({falta})")
        return
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-lmx-"))
    env = dict(ENV, CECE_HOME=str(casa), CECE_PRUEBA_FAST="1", NO_PROXY="127.0.0.1", no_proxy="127.0.0.1")
    como = ["--max", "24", "--temp", "0", "--pensar", "no", "--sin-revisar", "--sin-plugins", "--sin-memoria"]
    quedo = lambda t: [x for x in t.split("AI ›", 1)[-1].split("\n") if x.strip()][:1]
    srv = None
    try:
        c, s = prog(["chat", str(modelo), "--engine", "gigant-fast"] + como, env=env, entrada="hola\n", timeout=300)
        c2, s2 = prog(["chat", str(modelo), "--engine", "own"] + como, env=env, entrada="hola\n", timeout=300)
        comprobar("Fast Motor: escribe lo mismo que el motor propio", c or c2, s + s2 + f"\nigual: {quedo(s) == quedo(s2) != []}", 0,
                  ["🏁 Cece Gigant Model Fast Motor (reads and writes) · qwen35moe", "the text can change a little (exact: --precision strict)", "tok/s", "igual: True"], ["going on with another engine"])
        c, s = prog(["bench", str(modelo), "--engine", "gigant-fast", "--precision", "strict", "--prompt", "120", "--gen", "64", "--rep", "2"], env=env, timeout=300)
        comprobar("Fast Motor: bench (lee el prompt entero cada vez), con los expertos exactos", c, s, 0, ["🎯 exact experts", "mean"], ["the text can change a little"])
        # (la primera respuesta larga no cuenta: aún está llenando la gráfica)
        apunte, largo = casa / "perfiles" / "velocidades.json", [x if x != "24" else "64" for x in como]
        apunte.unlink(missing_ok=True)
        c, s = prog(["chat", str(modelo), "--engine", "gigant-fast"] + largo, env=env, entrada="uno\ndos\ntres\nmar\nsol\nuno dos tres\n", timeout=300)
        notas = json.loads(apunte.read_text(encoding="utf-8")) if apunte.is_file() else {}
        comprobar("Fast Motor: se apunta la velocidad con la que escribe", c, s + "\n" + json.dumps(notas), 0, ['"fast"'])
        # ⚡ Un modelo que mezcla formatos en cada experto (Q2_K, Q3_K, Q4_K, IQ3_XXS, IQ3_S e IQ4_XS), con AVX-512 (si lo hay) y sin él.
        mezcla = pathlib.Path(modelo).with_name("lmx-qwen35moe-mezcla.gguf")
        if mezcla.is_file():
            r1, r2, r3 = (prog(["chat", str(mezcla), "--engine", m] + como, env=dict(env, **x), entrada="hola\n", timeout=300) for m, x in (("lmx", {}), ("lmx", {"LMX_NO512": "1"}), ("own", {})))
            comprobar("Fast Motor: los expertos con formatos mezclados y con Q2_K o Q3_K, igual que el motor propio", r1[0] or r2[0] or r3[0],
                      r1[1] + r2[1] + r3[1] + f"\niguales: {quedo(r1[1]) == quedo(r2[1]) == quedo(r3[1]) != []}", 0, ["Fast Motor (reads and writes) · qwen35moe", "iguales: True"], ["going on with another"])
        # 🎯 En una gráfica (la que simula Mesa, si está): los programas que elige dan lo mismo que los de siempre, también con las matrices en 4 bits,
        # y leer de golpe, proponer varias palabras y volver atrás, lo mismo que ir palabra a palabra.
        r = subprocess.run([str(exe), "fast", "--list-devices"], capture_output=True, text=True, timeout=120)
        cuatro = pathlib.Path(modelo).with_name("lmx-qwen35moe-4bits.gguf")
        for que, m, mas in (("formatos mezclados", mezcla, {}), ("las matrices en 4 bits", cuatro, {"LMX_C4": "1"})):
            if "llvmpipe" not in r.stdout or not m.is_file(): continue
            r1 = subprocess.run([str(exe), "fast", "--check", "--port", "0", "--device", "llvmpipe", "--context", "2048", "--model", str(m)], env=dict(env, LMX_ANY_DEVICE="1", LMX_WARMLOG="1", LP_NUM_THREADS="1", **mas),  # (con varios hilos, la de Mesa se cierra sola)
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace", timeout=600)
            comprobar("Fast Motor: en la gráfica, " + que, r1.returncode, r1.stdout, 0, ["the best program for each of", "going back after a wrong proposal", "All the same."] + (["mv_c4 1024x256"] if mas else ["experts on the card, down"]), ["BAD", "NOT the same"])
        # 🎮 En auto: un MoE que no cabe entero en una gráfica dedicada (de mentira: con 1,2 GB libres).
        auto = dict(env, CECE_PRUEBA_GPUS="NVIDIA GeForce RTX 5060 Laptop GPU|Vulkan|1.2|0|0000:01:00.0|aa")
        clave = next(iter(notas), "x")
        c, s = prog(["chat", str(modelo)] + como, env=auto, entrada="hola\n", timeout=300)
        c2, s2 = prog(["chat", str(modelo), "--fast-motor", "no"] + como, env=auto, entrada="hola\n", timeout=300)
        c3, s3 = prog(["chat", str(modelo), "--engine", "gigant"] + como, env=auto, entrada="hola\n", timeout=300)
        c4, s4 = prog(["chat", str(modelo), "--gigant", "no"] + como, env=auto, entrada="hola\n", timeout=300)
        comprobar("Fast Motor: auto lo elige si el modelo no cabe entero en la gráfica (y «--fast-motor no» lo apaga)", c or c2, s + "\n=== 2.ª\n" + s2 + f"\nuno: {'Fast Motor (reads' in s} · otro: {'Fast Motor (reads' in s2}", 0,
                  ["uno: True · otro: False"])
        comprobar("Fast Motor: «--engine gigant» también, y «--gigant no» lo apaga todo", c3 or c4, s3 + "\n=== 2.ª\n" + s4 + f"\nuno: {'Fast Motor (reads' in s3} · otro: {'Fast Motor (reads' in s4}", 0,
                  ["uno: True · otro: False"])
        (casa / "perfiles" / "velocidades.json").write_text(json.dumps({clave: {"fast": {"tok_s": 10, "cuando": time.time() // 1}, "ik": {"tok_s": 20, "cuando": time.time() // 1}}}))
        c, s = prog(["chat", str(modelo)] + como, env=auto, entrada="hola\n", timeout=300)
        comprobar("Fast Motor: si aquí otro motor va más rápido, auto usa ese y dice por qué", c, s, 0, ["With Cece Gigant Model Fast Motor this model wrote at 10.0 tok/s here, and with ik_llama.cpp at 20.0", "tok/s"], ["Fast Motor (reads"])
        # Sin gráfica de verdad (o con un modelo que no es para él): lo dice y sigue otro.
        nada = {k: v for k, v in auto.items() if k != "CECE_PRUEBA_FAST"}
        (casa / "perfiles" / "velocidades.json").unlink()
        c, s = prog(["chat", str(modelo)] + como, env=nada, entrada="hola\n", timeout=300)
        comprobar("Fast Motor: si no puede usar la gráfica, sigue otro motor", c, s, 0, ["Cece Gigant Model Fast Motor couldn't load the model", "can't use the graphics card", "going on with another engine", "tok/s"], ["Fast Motor (reads"])
        c, s = prog(["chat", str(modelo)] + como, env=nada, entrada="hola\n", timeout=300)
        comprobar("Fast Motor: y auto no lo vuelve a intentar cada vez", c, s, 0, ["tok/s"], ["Fast Motor"])
        # 🔀 Un modelo que llama.cpp aún no sabe abrir (Qwen4): lo abre él.
        nuevo = dict(env, CECE_PRUEBA_NO_ABRE="1")
        for m, orden in (("chat", ["chat", str(modelo), "--engine", "gigant-fast"] + como), ("bench", ["bench", str(modelo), "--engine", "gigant-fast", "--prompt", "20", "--gen", "20", "--rep", "1"])):
            c, s = prog(orden, env=nuevo, entrada="hola\n", timeout=300)
            comprobar(f"Fast Motor: {m} con un modelo que llama.cpp no abre", c, s, 0, ["Fast Motor (reads and writes) · qwen35moe"], ["going on with another engine", "runs it", "can't open"])
        # 🎮 Con la dedicada y la integrada elegidas a mano: va con la dedicada (la integrada usa la misma RAM que el procesador).
        c, s = prog(["chat", str(modelo), "--engine", "gigant-fast", "--gpu", "both"] + como, env=dict(nada, CECE_PRUEBA_GPUS=RTX + ";" + RADEON), entrada="hola\n", timeout=300)
        comprobar("Fast Motor: con la dedicada y la integrada elegidas, con la dedicada", c, s, 1, ["Without the AMD Radeon 780M", "can't use the graphics card", "nothing else runs it"], ["it only works with one", "tok/s", "going on with"])
        # 🔋 Un portátil sin el cargador: la dedicada, apagada.  Va con la integrada (y sin una dedicada que esté apagada, no).
        sola = dict(auto, CECE_PRUEBA_GPUS=RADEON)
        apagada = dict(sola, CECE_PRUEBA_PARADAS="NVIDIA GeForce RTX 5060 Laptop GPU|0|1")
        c, s = prog(["chat", str(modelo), "--engine", "gigant-fast"] + como, env=apagada, entrada="hola\n", timeout=300)
        comprobar("Fast Motor: con la dedicada apagada, la integrada, y lo dice", c, s, 0, ["Your dedicated graphics card is off, so it uses the AMD Radeon 780M", "Fast Motor (reads and writes)", "tok/s"], ["going on with another"])
        c, s = prog(["chat", str(modelo), "--engine", "gigant-fast"] + como, env={k: v for k, v in sola.items() if k != "CECE_PRUEBA_FAST"}, entrada="hola\n", timeout=300)
        comprobar("Fast Motor: él y nada más: si no puede (solo hay una integrada), dice por qué y no sigue otro", c, s, 1, ["Cece Gigant Model Fast Motor can't open", "it needs a dedicated graphics card", "nothing else runs it", "--engine gigant"], ["tok/s", "is off, so", "ik_llama.cpp", "own engine"])
        # 👁 Con una imagen que mirar, un motor que ve (este no): antes se volvía a abrir este, y la imagen no se miraba.
        ojos = pathlib.Path(modelo).parent / "vision" / "mmproj-prueba-F32.gguf"
        if ojos.is_file():
            (casa / "ojos").mkdir()
            shutil.copy(ojos, casa / "ojos"); shutil.copy(modelo, casa / "ojos")
            con = str(casa / "ojos" / pathlib.Path(modelo).name)
            (c, s), (c2, s2) = (prog(["chat", con, "--engine", "gigant", "--vision", v] + como, env=dict(auto, CECE_HOME=str(casa / "otra")), entrada="hola\n", timeout=300) for v in ("yes", "always"))
            comprobar("Fast Motor: el texto, con él; con una imagen, con un motor que ve", c or c2, s + "\n=== 2.ª\n" + s2 + f"\nuno: {'Fast Motor (reads' in s} · otro: {'Fast Motor (reads' in s2}", 0, ["uno: True · otro: False"])
        denso = pathlib.Path(modelo).with_name("llama-dense.gguf")
        if denso.is_file():
            c, s = prog(["chat", str(denso), "--engine", "gigant-fast"] + como, env=env, entrada="hola\n", timeout=300)
            c2, s2 = prog(["bench", str(denso), "--engine", "fast", "--prompt", "8", "--gen", "4", "--rep", "1"], env=env, timeout=300)
            comprobar("Fast Motor: con un modelo sin expertos, lo dice (chat y bench)", c, s + "\n=== bench\n" + s2 + f"\nbench: {c2}", 1, ["it only makes sense with MoE models", "nothing else runs it", "bench: 1"], ["tok/s"])
        # 🌐 Por la API de Cece: en corriente, sin ella y con dos seguidas.
        with socket.socket() as x: x.bind(("127.0.0.1", 0)); puerto = x.getsockname()[1]
        srv = subprocess.Popen([PROGRAMA, "serve", str(modelo), "--engine", "gigant-fast", "--port", str(puerto), "--sin-movil", "--sin-revisar", "--sin-color"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        def pedir(d, espera=60):
            for _ in range(espera * 5):
                try:
                    r = urllib.request.Request(f"http://127.0.0.1:{puerto}/v1/chat/completions", json.dumps(d).encode(), {"Content-Type": "application/json"})
                    with urllib.request.urlopen(r, timeout=120) as x: return x.read().decode("utf-8", "replace")
                except (urllib.error.URLError, ConnectionError) as e:
                    if isinstance(e, urllib.error.HTTPError): return f"HTTP {e.code} " + e.read().decode("utf-8", "replace")
                    time.sleep(0.2)
            return "no responde"
        d = {"model": pathlib.Path(modelo).stem, "messages": [{"role": "user", "content": "hola"}], "max_tokens": 24, "temperature": 0}
        a_, b_ = pedir(d), pedir(dict(d, stream=True))
        try:
            uno = json.loads(a_)["choices"][0]["message"]["content"]
            dos = "".join(json.loads(l[6:])["choices"][0]["delta"].get("content") or "" for l in b_.splitlines() if l.startswith("data: {") and json.loads(l[6:]).get("choices"))
        except (ValueError, KeyError, IndexError): uno, dos = "", "x"
        srv.kill(); srv.wait()
        # 👁 Una imagen por el servidor: el motor que ve la mira (y nada más), y contesta Fast Motor con lo que vio.  La misma pregunta no la
        # vuelve a mirar; otra pregunta con la misma imagen, sí.
        if ojos.is_file() and os.name != "nt":
            falso, reg = casa / "ik-de-mentira", casa / "arranques.txt"
            falso.write_text(IK_DE_MENTIRA, encoding="utf-8")
            falso.chmod(0o755)
            reg.write_text("")
            con = casa / "ojos" / pathlib.Path(modelo).name
            with open(casa / "servir.txt", "w", encoding="utf-8") as sale:
                srv = subprocess.Popen([PROGRAMA, "serve", str(con), "--engine", "gigant-fast", "--port", str(puerto), "--sin-movil", "--sin-revisar", "--sin-color"], stdout=sale, stderr=sale,
                                       env=dict(auto, CECE_HOME=str(casa / "mira"), CECE_IK_SERVIDOR=str(falso), CECE_SIN_DFLASH="1", REGISTRO_MENTIRA=str(reg)))
            foto = {"type": "image_url", "image_url": {"url": "data:image/png;base64," + base64_png()}}
            va = lambda t: pedir(dict(d, model=con.stem, messages=[{"role": "user", "content": [{"type": "text", "text": t}, foto]}]))
            r1 = pedir(dict(d, model=con.stem))
            r2, r3 = va("¿Qué animal hay?"), va("¿Qué animal hay?")
            antes = reg.read_text(encoding="utf-8").count("capas=")
            r4, sale = va("¿De qué color es?"), (casa / "servir.txt").read_text(encoding="utf-8")
            apuntado = "\n".join(f.read_text(encoding="utf-8") for f in (casa / "mira").rglob("*.png.txt"))
            r = reg.read_text(encoding="utf-8")
            comprobar("👁 Fast Motor: el que ve mira la imagen y vuelve el rápido, que contesta", 0,
                      sale[-2500:] + "\n" + r + apuntado + f"\nbien: {all(chr(34) + 'choices' + chr(34) in x for x in (r1, r2, r3, r4))} · abre Fast Motor {sum(x.startswith('✓ ') and 'Fast Motor (reads' in x for x in sale.splitlines())} veces · mira {antes} y {r.count('capas=')} · apuntadas {apuntado.count('[👁 What you see in the image: un gato azul]')}", 0,
                      ["bien: True · abre Fast Motor 3 veces · mira 1 y 2 · apuntadas 2", "looks at it with its vision, and then the fast engine answers", "ojos=True", "«¿Qué animal hay?»"], ["didn't start", "couldn't look"])
            # ⏹ Por el panel se ve lo que va viendo, y el botón de parar lo corta (y no apunta una descripción a medias).
            raiz, ev, t0 = f"http://127.0.0.1:{puerto}", [], time.time()
            ficha = re.search(r'TOKEN\s*=\s*"([^"]+)"', urllib.request.urlopen(raiz + "/", timeout=60).read().decode()).group(1)
            manda = lambda ruta, x: urllib.request.urlopen(urllib.request.Request(raiz + ruta, json.dumps(x).encode(), {"Content-Type": "application/json", "X-Cece-Token": ficha}), timeout=120)
            png_prueba(casa / "otra.png")
            otra = "data:image/png;base64," + __import__("base64").b64encode((casa / "otra.png").read_bytes()).decode()
            for l in manda("/api/chat", {"mensaje": "LENTO ¿qué hay?", "nivel": "no", "imagenes": [otra]}):
                if not l.startswith(b"data: "): continue
                ev.append(json.loads(l[6:]))
                if "trozo5" in ev[-1].get("texto", "") and ev[-1]["tipo"] == "estado" and not any(x == "parado" for x in ev):
                    manda(f"/api/chats/{next(x['chat'] for x in ev if isinstance(x, dict) and x['tipo'] == 'inicio')}/parar", {}).read()
                    ev.append("parado")
            tarda = time.time() - t0
            sin = [f.name for f in (casa / "mira").rglob("*.png") if not f.with_name(f.name + ".txt").exists()]
            comprobar("👁 Fast Motor: el panel dice lo que va viendo, y al parar se corta y no se apunta a medias", 0,
                      "\n".join(json.dumps(x, ensure_ascii=False)[:200] for x in ev[-12:]) + f"\nparado: {'parado' in ev} · a tiempo: {tarda < 15} · sin apuntar: {len(sin)}", 0,
                      ["Looking at the image: ", "parado: True · a tiempo: True · sin apuntar: 1"], ['"tipo": "error"'])
        comprobar("Fast Motor: por el servidor de Cece, igual en corriente que sin ella", 0, a_ + "\n" + b_[-1500:] + f"\nigual: {uno.strip() == dos.strip() != ''}", 0, ["igual: True", "[DONE]"], ["HTTP 5"])
    finally:
        if srv: srv.kill(); srv.wait()
        shutil.rmtree(casa, ignore_errors=True)


# 🏁 Un motor rápido de mentira: apunta lo que le piden y contesta una frase.
RAPIDO_DE_MENTIRA = r'''#!/usr/bin/env python3
import json, os, socketserver, sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
a = sys.argv[1:]
if "--version" in a: print("cece-fast 0"); sys.exit(0)
if "fast" not in a: sys.exit(1)
apunta = lambda j: open(os.environ["FALSO_LOG"], "a", encoding="utf-8").write(json.dumps(j, ensure_ascii=False) + "\n")
apunta({"abre": a})
class S(BaseHTTPRequestHandler):
    def log_message(self, *x): pass
    def manda(self, b):
        self.send_response(200); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def do_GET(self): self.manda(b"{}")
    def do_POST(self):
        j = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        apunta(dict(j, ruta=self.path))
        if self.path != "/v1/chat/completions": return self.manda(b"{}")
        self.send_response(200); self.send_header("Content-Type", "text/event-stream"); self.end_headers()
        dice = "Un saludo" if "Name this conversation" in str(j["messages"][-1]["content"]) else "Hola, aquí estoy."
        fin = {"choices": [{"index": 0, "delta": {}, "finish_reason": "stop"}], "usage": {"prompt_tokens": 100, "completion_tokens": 5, "prompt_tokens_details": {"cached_tokens": 40}},
               "timings": {"prompt_per_second": 300.0, "predicted_per_second": 50.0}}
        for x in ({"choices": [{"index": 0, "delta": {"content": dice}}]}, fin): self.wfile.write(("data: " + json.dumps(x) + "\n\n").encode())
        self.wfile.write(b"data: [DONE]\n\n")
class Srv(ThreadingHTTPServer):
    def server_bind(self):  # (sin preguntar cómo se llama este equipo: en un Mac de GitHub tarda medio minuto)
        socketserver.TCPServer.server_bind(self)
        self.server_name, self.server_port = "aqui", self.server_address[1]
s = Srv(("127.0.0.1", int(a[a.index("--port") + 1])), S)
print("[cece] turbo false\n[cece] ready", file=sys.stderr, flush=True)
s.serve_forever()
'''


def probar_ya_leido(modelo):
    """📌 El motor rápido no lee dos veces lo mismo: lo fijo va delante y con su medida, los recados no cambian el principio, y lo de una charla borrada se borra.
    🔌 Los complementos de otros arrancan por detrás; ⚡ y al empezar a escribir se abre el modelo."""
    if os.name == "nt" or not modelo:
        return
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-leido-"))
    datos, falso, reg = casa / "datos", casa / "gigant", casa / "pedidos.jsonl"
    falso.write_text(RAPIDO_DE_MENTIRA, encoding="utf-8")
    falso.chmod(0o755)
    reg.write_text("")
    lento = casa / "lento.py"
    lento.write_text('''import json, sys, time
time.sleep(4)
for l in sys.stdin:
    j = json.loads(l)
    if "id" not in j: continue
    r = {"tools": [{"name": "del_reves", "description": "Reverses a text.", "inputSchema": {"type": "object", "properties": {"t": {"type": "string"}}}}]} if j["method"] == "tools/list" else {"protocolVersion": "2025-06-18", "capabilities": {}}
    print(json.dumps({"jsonrpc": "2.0", "id": j["id"], "result": r}), flush=True)
''', encoding="utf-8")
    env = dict(ENV, CECE_HOME=str(datos), CECE_GIGANT=str(falso), CECE_PRUEBA_FAST="1", FALSO_LOG=str(reg), NO_PROXY="127.0.0.1", no_proxy="127.0.0.1")
    pedidos = lambda: [json.loads(l) for l in reg.read_text(encoding="utf-8").splitlines()]
    plano = lambda j: "\n".join(f"[{m['role']}]{m['content']}" for m in j["messages"])
    srv = None
    try:
        prog(["settings", "motor", "gigant-fast"], env=env)
        prog(["settings", "pensar", "alto"], env=env)
        c, s = prog(["plugins", "add", "lento", sys.executable, str(lento), "--yes"], env=env)
        with socket.socket() as x: x.bind(("127.0.0.1", 0)); puerto = x.getsockname()[1]
        srv = subprocess.Popen([PROGRAMA, "serve", str(modelo), "--port", str(puerto), "--sin-movil", "--sin-revisar", "--sin-color"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        tok = {}

        def pide(ruta, cuerpo=None, metodo=None):
            for _ in range(120):
                try:
                    q = urllib.request.Request(f"http://127.0.0.1:{puerto}{ruta}", data=json.dumps(cuerpo).encode() if cuerpo is not None else None, method=metodo, headers={"Content-Type": "application/json", **tok})
                    return urllib.request.build_opener(urllib.request.ProxyHandler({})).open(q, timeout=120).read().decode("utf-8", "replace")
                except urllib.error.URLError as e:
                    if isinstance(e, urllib.error.HTTPError): return e.read().decode("utf-8", "replace")
                    time.sleep(0.25)
            return ""

        tok["X-Cece-Token"] = re.search(r'TOKEN\s*=\s*"([^"]+)"', pide("/")).group(1)
        # ⚡ Al empezar a escribir (y nada más): el modelo ya se abre.
        pide("/api/adelantar", {"modelo": "", "modo": ""})
        for _ in range(60):
            if pedidos(): break
            time.sleep(0.25)
        comprobar("⚡ al empezar a escribir se abre el modelo, sin preguntarle nada", 0, json.dumps(pedidos()), 0, ['"abre": ["fast"', '"--keep"'], ['"messages"'])

        def di(texto, chat=""):
            t0 = time.time()
            evs = [json.loads(l[6:]) for l in pide("/api/chat", {"mensaje": texto, "chat": chat, "nivel": "", "memoria": True, "web": True, "modo": "estandar"}).splitlines() if l.startswith("data: {")]
            return next((e["chat"] for e in evs if e.get("tipo") == "inicio"), ""), time.time() - t0

        a, primera = di("hola")
        a, _ = di("explica que es una matriz", a)
        b, _ = di("cuenta un chiste sobre gatos")
        v = [j for j in pedidos() if j.get("ruta") == "/v1/chat/completions"]
        fijo = [plano(j).encode()[:len("[system]") + j.get("cece_base", 0)] for j in v]
        todas = f"peticiones {len(v)} · fijo igual: {len(set(fijo)) == 1 and len(fijo[0]) > 3000} · con las herramientas: {b'leer_archivo(' in fijo[0] and b'</tool_response>' in fijo[0]} · sin la carpeta ni la fecha: {b'Work folder' not in fijo[0] and b'Today' not in fijo[0]}"
        todas += f" · y detrás van: {all('Work folder' in plano(j) and 'Today: ' in plano(j) for j in v)} · el nivel, siempre el mismo: {[j.get('reasoning_effort') for j in v] == ['high'] * len(v)}"
        rec = [j for j in v if j.get("cece_errand")]
        todas += f" · recados: {len(rec) >= 2 and all('[Notice from the app' in j['messages'][-1]['content'] and j.get('cece_no_think') for j in rec)} · la pregunta piensa: {[bool(j.get('cece_no_think')) for j in v if not j.get('cece_errand')]}"
        todas += f" · cada uno de su charla: {sorted({j.get('cece_chat') for j in v}) == sorted([a, b])}"
        comprobar("📌 lo fijo de las instrucciones va delante, medido y siempre igual; el título y las notas no cambian el principio", 0, todas, 0,
                  ["fijo igual: True", "con las herramientas: True", "sin la carpeta ni la fecha: True", "y detrás van: True", "el nivel, siempre el mismo: True", "recados: True", "la pregunta piensa: [True, False, False]", "cada uno de su charla: True"])
        # 🔌 La primera vez se espera a un complemento nuevo; después ya se sabe qué trae, y arranca por detrás.
        memo = (datos / "mcp-herramientas.json").read_text(encoding="utf-8")
        srv.kill(); srv.wait()
        srv = subprocess.Popen([PROGRAMA, "serve", str(modelo), "--port", str(puerto), "--sin-movil", "--sin-revisar", "--sin-color"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        tok["X-Cece-Token"] = re.search(r'TOKEN\s*=\s*"([^"]+)"', pide("/")).group(1)
        _, segunda = di("hola otra vez")
        ult = [j for j in pedidos() if j.get("ruta") == "/v1/chat/completions" and not j.get("cece_errand")]
        # (en 2.048 palabras de contexto no siempre caben todas: lo que importa es que lo fijo sea igual que cuando estaba arrancado)
        igual = len(ult) == 4 and plano(ult[-1]).encode()[:len("[system]") + ult[-1].get("cece_base", 0)] == fijo[0]
        comprobar("🔌 los complementos de otros no hacen esperar (menos la primera vez), y el modelo los conoce igual", c, f"primera {primera:.1f} s, segunda {segunda:.1f} s · la primera espera: {primera > 4} · la segunda no: {segunda < 3.5} · "
                  f"lo conoce igual: {igual} · apuntado sin sus claves: {'del_reves' in memo and 'lento.py' not in memo}", 0, ["la primera espera: True", "la segunda no: True", "lo conoce igual: True", "apuntado sin sus claves: True"])
        # 🗑 Lo que se guarda leído de una charla se va con ella, y lo de todas al olvidar un recuerdo.
        d = datos / "fast" / "leido" / "0123456789abcdef"
        d.mkdir(parents=True)
        for n in (f"c-{a}.bin", f"c-{b}.bin", "c-otra.bin", "i-00.bin"): (d / n).write_text("x")
        pide(f"/api/chats/{a}", metodo="DELETE")
        uno = sorted(x.name for x in d.iterdir())
        prog(["chats", "borrar", b], env=env)
        dos = sorted(x.name for x in d.iterdir())
        avisado = [j.get("chat") for j in pedidos() if j.get("ruta") == "/forget"]
        di("olvida que me gustan los gatos")
        tres = sorted(x.name for x in d.iterdir())
        comprobar("🗑 al borrar una charla, tampoco queda lo que había leído de ella", 0, f"{uno == sorted([f'c-{b}.bin', 'c-otra.bin', 'i-00.bin'])} {dos == ['c-otra.bin', 'i-00.bin']} {tres == ['i-00.bin']} avisado {avisado == [a]}", 0, ["True True True avisado True"])
        srv.kill(); srv.wait(); srv = None
        prog(["settings", "keep-read", "no"], env=env)
        n = len(pedidos())
        c, s = prog(["chat", str(modelo), "--sin-revisar", "--max", "8"], env=env, entrada="hola\n", timeout=120)
        comprobar("📌 apagado, no guarda nada y borra lo que había", c, s + f"\nabre con --keep: {any('--keep' in j['abre'] for j in pedidos()[n:] if 'abre' in j)} · queda: {(datos / 'fast' / 'leido').exists()}", 0, ["Hola, aquí estoy.", "abre con --keep: False · queda: False"])
    finally:
        if srv: srv.kill(); srv.wait()
        shutil.rmtree(casa, ignore_errors=True)


def probar_al_dia(repo):
    """🔄 Cece se pone al día sola (aquí, sin instalar nada: no está en su carpeta) y el robot que trae las versiones del motor rápido."""
    import http.client
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-al-dia-"))
    env = dict(ENV, CECE_HOME=str(casa), CECE_PRUEBA_VERSION="999.0.0", NO_PROXY="127.0.0.1", no_proxy="127.0.0.1")
    nota = lambda: json.loads((casa / "al-dia.json").read_text(encoding="utf-8")) if (casa / "al-dia.json").is_file() else {}
    srv = None
    try:
        c, s = prog(["__al-dia"], env=env)
        c2, s2 = prog(["__al-dia"], env=env)
        comprobar("al día: hay una versión nueva, lo dice, y no vuelve a mirar enseguida", c or c2, s + f"\nhay: {nota().get('hay')} · otra vez: [{s2.strip()}]", 0, ["Cece 999.0.0 is out", "cece update program", "hay: 999.0.0 · otra vez: []"], ["Installing"])
        c, s = prog(["__al-dia", "--ya"], env=dict(env, CECE_PRUEBA_VERSION="1.0.0"))
        c2, s2 = prog(["__al-dia", "--ya"], env=dict(env, CECE_PRUEBA_VERSION="<html>99.9.9"))
        comprobar("al día: una más vieja, o algo que no es una versión, no", c or c2, s + s2 + f"\nhay: [{nota().get('hay')}]", 0, ["it's the latest version", "hay: []"], ["is out"])
        c, s = prog(["settings", "update", "notify"], env=env)
        c2, s2 = prog(["settings", "actualizar", "no"], env=env)
        (casa / "al-dia.json").unlink()
        c3, s3 = prog(["__al-dia"], env=env)
        comprobar("al día: el ajuste, y apagado no mira", c or c2 or c3, s + s2 + f"\napagado: [{s3.strip()}] {nota()}", 0, ["actualizar = avisar", "actualizar = no", "apagado: [] {}"])
        prog(["settings", "actualizar", "auto"], env=env)
        prog(["__al-dia", "--ya"], env=env)
        with socket.socket() as x: x.bind(("127.0.0.1", 0)); puerto = x.getsockname()[1]
        srv = subprocess.Popen([PROGRAMA, "serve", "--port", str(puerto), "--sin-movil", "--sin-revisar", "--sin-color"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        def pide(ruta, token=""):
            for _ in range(120):
                try:
                    h = http.client.HTTPConnection("127.0.0.1", puerto, timeout=60)
                    h.request("GET", ruta, headers={"X-Cece-Token": token})
                    return h.getresponse().read().decode("utf-8", "replace")
                except OSError: time.sleep(0.25)
            return ""
        web = pide("/")
        estado = json.loads(pide("/api/estado", re.search(r'TOKEN\s*=\s*"([^"]+)"', web).group(1)))
        comprobar("al día: el panel lo sabe", 0, json.dumps(estado.get("al_dia")), 0, ['"hay": "999.0.0"', '"puesta": ""'])
        # 🏁 El modo nuevo está en el panel y en la terminal, y el nombre del proyecto en el que se basa solo sale en los créditos.
        c, s = prog(["help"], env=env)
        c2, s2 = prog(["settings"], env=env)
        textos = {"panel": web, "ayuda": s, "ajustes": s2} | {f: (repo / f).read_text(encoding="utf-8") for f in ("README.md", "docs/CAMBIOS.md", "docs/SERVIDOR.md", "docs/DETALLES.md", "docs/RUST.md")}
        otro = "local" + "maxxer"
        comprobar("Cece Gigant Model Fast Motor: en el panel, en la ayuda y en los ajustes, con su nombre y ningún otro", c or c2,
                  f"sale en: {[k for k, t in textos.items() if otro in t.lower()]} · créditos: {otro in (repo / 'nucleo' / 'AVISOS.md').read_text(encoding='utf-8').lower()} · falta en: {[k for k in ('panel', 'ayuda', 'README.md') if 'gigant-fast' not in textos[k] or 'Cece Gigant Model Fast Motor' not in textos[k]]}", 0,
                  ["sale en: [] · créditos: True · falta en: []"])
    finally:
        if srv: srv.kill(); srv.wait()
        shutil.rmtree(casa, ignore_errors=True)
    # 🤖 El robot (scripts/fast_al_dia.py), con dos repositorios de juguete.
    if not shutil.which("git"):
        return
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-robot-"))
    try:
        motor, suyo = casa / "motor", lambda *a, **k: subprocess.run(["git", "-C", str(casa / "motor"), "-c", "user.name=x", "-c", "user.email=x@x", "-c", "commit.gpgsign=false", "-c", "core.autocrlf=false", *a],
                                                                      capture_output=True, text=True, encoding="utf-8", check=True, **k).stdout
        def pon(ruta, texto):
            f = motor / ruta
            f.parent.mkdir(parents=True, exist_ok=True)
            f.write_text(texto, encoding="utf-8", newline="\n")
        cuerpo = "".join(f"fn linea{i}() {{}}\n" for i in range(30))
        motor.mkdir()
        subprocess.run(["git", "init", "-q", "-b", "main", str(motor)], check=True)
        pon("engine/src/a.rs", cuerpo); pon("engine/Cargo.toml", "[package]\n"); pon("README.md", "x\n")
        suyo("add", "-A"); suyo("commit", "-q", "-m", "uno")
        base = suyo("rev-parse", "HEAD").strip()
        pon("engine/src/a.rs", cuerpo.replace("fn linea20() {}", "fn linea20() { de_cece() }"))
        parche = suyo("diff", "HEAD", "--", "engine")
        suyo("checkout", "-q", "--", ".")
        def robot(que, texto=None, fecha="2020-01-01T00:00:00Z"):
            copia = casa / "repo"
            shutil.rmtree(copia, ignore_errors=True)
            for f in ("CMakeLists.txt", "README.md", "src/cece-local-ai-run.cpp", "src/motor_fast.hpp", "docs/CAMBIOS.md"):
                (copia / f).parent.mkdir(parents=True, exist_ok=True)
                shutil.copy(repo / f, copia / f)
            cm = copia / "CMakeLists.txt"
            cm.write_text(re.sub(r"CECE_FAST_COMMIT [0-9a-f]{40}", "CECE_FAST_COMMIT " + base, cm.read_text(encoding="utf-8")), encoding="utf-8")
            (copia / "cmake" / "fast").mkdir(parents=True)
            (copia / "cmake" / "fast" / "fast.patch").write_text(parche, encoding="utf-8", newline="\n")
            suyo("checkout", "-q", "--force", "-B", "main", base)
            if texto is not None:
                pon(que, texto)
                suyo("add", "-A"); suyo("commit", "-q", "-m", "dos", env=dict(os.environ, GIT_COMMITTER_DATE=fecha))
            suyo("update-ref", "refs/remotes/origin/main", "HEAD")
            r = subprocess.run([sys.executable, "-I", str(repo / "scripts" / "fast_al_dia.py"), "--repo", str(copia), "--motor", str(motor)], capture_output=True, text=True, encoding="utf-8", env=dict(os.environ, PYTHONIOENCODING="utf-8"))
            return (r.stdout.strip().splitlines() or [r.stderr[-300:]])[-1], copia
        nada = robot("")[0]
        fuera = robot("README.md", "otra cosa\n")[0]
        hoy = robot("engine/src/a.rs", "// nueva\n" + cuerpo, time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()))[0]
        abre = robot("engine/src/a.rs", cuerpo + 'fn x() { std::process::Command::new("cmd"); }\n')[0]
        dep = robot("engine/Cargo.toml", '[package]\nureq = "2"\n')[0]
        choca = robot("engine/src/a.rs", cuerpo.replace("fn linea20() {}", "fn otra() {}"))[0]
        bien, copia = robot("engine/src/a.rs", "// nueva\n" + cuerpo)
        hecho = (copia / "cmake/fast/fast.patch").read_text(encoding="utf-8")
        comprobar("🤖 el robot del motor rápido: lo que no toca su motor o es de hoy, no", 0, f"nada: {nada} · fuera: {fuera} · hoy: {hoy}", 0, ["nada: igual · fuera: igual · hoy: igual"])
        comprobar("🤖 el robot: lo que abre programas, trae dependencias o ya no encaja lo mira una persona", 0, f"{abre}\n{dep}\n{choca}", 0, ["abre otros programas", "cambia engine/Cargo.toml", "ya no encaja (engine/src/a.rs)"], ["listo"])
        comprobar("🤖 el robot: una nueva que encaja, con lo de Cece encima y su número de versión", 0,
                  bien + f"\nparche: {'de_cece()' in hecho and '// nueva' not in hecho} · commit: {base not in (copia / 'CMakeLists.txt').read_text(encoding='utf-8')} · versión: {bien.split()[-1] in (copia / 'src/cece-local-ai-run.cpp').read_text(encoding='utf-8')} "
                  f"· apuntado: {(copia / 'docs/CAMBIOS.md').read_text(encoding='utf-8').count(bien.split()[-1])}", 0, ["listo ", "parche: True · commit: True · versión: True · apuntado: 1"])
    finally:
        def soltar(f, ruta, _): os.chmod(ruta, 0o700); f(ruta)   # (Windows: los archivos de git son de solo lectura)
        shutil.rmtree(casa, onerror=soltar)


def probar_plugins_github():
    """🐙 plugins de GitHub con solo la URL: instalar, usar sus skills, permisos, ponerlos al día y quitarlos (GitHub de mentira)."""
    import io, tarfile
    datos = pathlib.Path(tempfile.mkdtemp(prefix="cece-git-"))
    skill = lambda n, d, x="Do it well.": f"---\nname: {n}\ndescription: {d}\n---\n\n# {n}\n{x}\n"
    repos = {"yo/super": {".claude-plugin/plugin.json": '{"name": "super", "version": "1.0", "mcpServers": {"raro": {"command": "programa-raro", "args": ["--x"]}}}', "LICENSE": "MIT License\n\nPermission is hereby granted, free of charge, to any",
                          "hooks/hooks.json": "{}", "install.sh": "touch /tmp/no-se-ejecuta", "docs/skills/otra/SKILL.md": skill("otra", "x"),
                          "skills/security-review/SKILL.md": skill("security-review", "Review code to find security problems", "CLAVE-SEGURIDAD. See references/lista.md"), "skills/security-review/references/lista.md": "LISTA-DENTRO",
                          "skills/docker/SKILL.md": skill("docker", "Docker images"), "commands/tdd.md": "Write the tests first: $ARGUMENTS", "agents/planner.md": skill("planner", "Plans work")},
             "yo/dado": {"dado/plugin.json": json.dumps({"nombre": "hora", "herramientas": [{"nombre": "tirar_dado", "descripcion": "Tira un dado", "archivo": "dado.py"}]}), "dado/dado.py": "print('HA SALIDO UN 4')"},
             "yo/nada": {"main.c": "int main() {}"}}
    commit, pedidos = {"yo/super": "a" * 40, "yo/dado": "b" * 40, "yo/nada": "c" * 40}, []

    class GitHub(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def do_GET(self):
            pedidos.append(self.path)
            v = self.path.strip("/").split("/")
            quien = "/".join(v[1:3] if v[0] == "repos" else v[:2])
            b = b""
            if quien in repos and v[0] == "repos": b = commit[quien].encode()
            elif quien in repos:
                f = io.BytesIO()
                with tarfile.open(fileobj=f, mode="w:gz", format=tarfile.PAX_FORMAT, pax_headers={"comment": commit[quien]}) as t:
                    for n, x in repos[quien].items():
                        i = tarfile.TarInfo("repo-main/" + n); i.size = len(x.encode()); t.addfile(i, io.BytesIO(x.encode()))
                    i = tarfile.TarInfo("repo-main/skills/docker/fuera"); i.type = tarfile.SYMTYPE; i.linkname = "/etc/passwd"; t.addfile(i)
                    i = tarfile.TarInfo("repo-main/../../fuera.txt"); i.size = 1; t.addfile(i, io.BytesIO(b"x"))
                b = f.getvalue()
            self.send_response(200 if b else 404); self.end_headers(); self.wfile.write(b)
    s = http.server.ThreadingHTTPServer(("127.0.0.1", 0), GitHub); threading.Thread(target=s.serve_forever, daemon=True).start()
    env = dict(ENV, CECE_HOME=str(datos), CECE_PRUEBA_GITHUB=f"http://127.0.0.1:{s.server_address[1]}", CECE_PRUEBA_SIN_ESPERA="1", NO_PROXY="127.0.0.1", no_proxy="127.0.0.1")
    def c(nombre, args, espera=(), rc=0, entrada="", no=()):
        r, x = correr([PROGRAMA, "plugins", *args, "--sin-color"], entrada, 120, env)
        comprobar("plugins de GitHub: " + nombre, r, x, rc, espera, no)
        return x
    try:
        r, x = correr([PROGRAMA, "plugins", "install", "yo/super", "--sin-color"], "", 120, env)
        if "built without Rust" in x:
            print("(sin Rust en esta copia: los plugins de GitHub no van)")
            return
        comprobar("plugins de GitHub: instalar con la URL", r, x, 0, ["super is ready", "2 skills · 1 agent · 1 command · 1 MCP server", "license: MIT", "hooks", "programa-raro --x", "Add it? [y/N]"], ["✗"])
        carpeta = datos / "plugins-github" / "yo__super"
        fuera = [n for n in ("install.sh", "hooks", "docs", "skills/docker/fuera") if (carpeta / "archivos" / n).exists() or (carpeta / "archivos" / n).is_symlink()] + [str(f) for f in datos.rglob("fuera.txt")]
        mcp = datos / "UserAndChats" / "mcp.json"
        comprobar("plugins de GitHub: ni instaladores, ni hooks, ni enlaces, ni rutas de fuera, ni MCP sin decir que sí", 0,
                  f"fuera {fuera} mcp {mcp.exists() and 'raro' in mcp.read_text()} sobra {sorted(x.name for x in (datos / 'plugins-github').iterdir())}", 0, ["fuera []", "mcp False", "sobra ['yo__super']"])
        c("la segunda vez, ya está", ["install", "[yo/super: cosas](https://github.com/yo/super)"], ["already up to date"])
        c("buscar una skill en español", ["skills", "revisa la seguridad del código"], ["/super:security-review"])
        c("leer una skill", ["skills", "security-review"], ["CLAVE-SEGURIDAD"])
        c("la IA la busca", ["test", "usar_skill", "buscar=security"], ["super:security-review: Review code"])
        c("la IA la lee, con sus archivos", ["test", "usar_skill", "nombre=security-review"], ["CLAVE-SEGURIDAD", "references/lista.md"])
        c("la IA lee uno de sus archivos", ["test", "usar_skill", "nombre=security-review", "archivo=references/lista.md"], ["LISTA-DENTRO"])
        c("y ninguno de fuera", ["test", "usar_skill", "nombre=security-review", "archivo=../../../cece-repo.json"], ["isn't a file of that skill"], rc=1)
        # Lo que ejecuta programas: apagado hasta decir que sí, aunque se haga pasar por uno de Cece («hora»).
        c("las herramientas se preguntan aparte", ["install", "https://github.com/yo/dado"], ["dado is ready", "run programs on this computer", "tirar_dado: dado.py", "They stay off"])
        c("sin permiso no se cargan", ["test", "tirar_dado"], ["your permission"], rc=1)
        c("con permiso, sí", ["allow", "dado"], [], entrada="y\n")
        c("y la herramienta va", ["test", "tirar_dado"], ["HA SALIDO UN 4"])
        commit["yo/dado"] = "d" * 40
        repos["yo/dado"]["dado/dado.py"] = "print('OTRO PROGRAMA')"
        c("si cambia el código, se vuelve a preguntar", ["update", "dado"], ["dado is ready", "Let the AI use them?"])
        c("y mientras, no se ejecuta", ["test", "tirar_dado"], ["your permission"], rc=1, no=["OTRO PROGRAMA"])
        c("lista", [], ["From GitHub", "● super", "yo/dado"])
        c("apagado", ["off", "super"], ["off"])
        c("apagado, sus skills no están", ["skills", "docker"], ["0 of 0"])
        c("encendido", ["on", "super"], ["on"])
        c("quitar", ["remove", "dado"], ["dado: removed"])
        for n, u, e in (("no existe", "https://github.com/yo/no-existe", "GitHub has no repository"), ("no trae nada", "yo/nada", "nothing Cece can use"), ("no es GitHub", "https://gitlab.com/a/b", "only GitHub"), ("no es una URL", "hola", "isn't a repository")):
            c(n, ["install", u], ["✗", e], rc=1)
        quedan = sorted(x.name for x in (datos / "plugins-github").iterdir())
        comprobar("plugins de GitHub: no deja restos", 0, f"quedan {quedan}", 0, ["quedan ['yo__super']"])
        _github_panel(env, datos)
    finally:
        s.shutdown(); shutil.rmtree(datos, ignore_errors=True)


def _github_panel(env, datos):
    """Lo mismo desde el panel, y «/skill» en el chat con una IA de mentira."""
    from ia_falsa import CLAVE as CL, IaFalsa
    import ia_falsa, http.client
    ia, visto = IaFalsa(), []
    def contesta(u):
        visto.append(u)
        if u.startswith("[Instructions of"): return "HECHO"
        if "CLAVE-SEGURIDAD" in u: return "LEIDA"
        return '<tool_call>\n{"name": "usar_skill", "arguments": {"nombre": "super:security-review"}}\n</tool_call>' if u.startswith("revisa") else "Título"
    ia_falsa._Manejador.guiones["buena"] = [contesta] * 40
    with socket.socket() as k: k.bind(("127.0.0.1", 0)); puerto = k.getsockname()[1]
    srv = subprocess.Popen([PROGRAMA, "serve", "--port", str(puerto), "--no-phone", "--sin-color"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
    def pedir(m, r, c=None, t=""):
        h = http.client.HTTPConnection("127.0.0.1", puerto, timeout=90)
        h.request(m, r, json.dumps(c) if c is not None else None, {"Content-Type": "application/json", "X-Cece-Token": t})
        x = h.getresponse(); return x.status, x.read().decode("utf-8", "replace")
    try:
        for _ in range(150):
            try:
                if pedir("GET", "/health")[0] == 200: break
            except OSError: pass
            time.sleep(0.2)
        tok = re.search(r'const TOKEN = "([^"]+)"', pedir("GET", "/")[1]).group(1)
        rc, x = pedir("POST", "/api/plugins", {"accion": "github", "nombre": "https://github.com/yo/dado"}, tok)
        j = json.loads(x); d = next((p for p in j.get("de_github", []) if p["nombre"] == "dado"), {})
        comprobar("panel: instalar un plugin de GitHub", 0, f"{rc} {d.get('cuenta')} permitido={d.get('permitido')} puesto={j.get('puesto')} suyos={[p['nombre'] for p in j.get('de_cece', [])]}", 0, ["200 1 tool permitido=False puesto=dado"], ["'dado'", "'skills'"])
        rc, x = pedir("POST", "/api/plugins", {"accion": "permitir", "nombre": "dado", "si": True}, tok)
        ok = next(p for p in json.loads(x)["de_github"] if p["nombre"] == "dado")["permitido"]
        rc2, x2 = pedir("POST", "/api/plugins", {"accion": "mcp", "nombre": "super", "cual": "no-es-suyo"}, tok)
        rc3, x3 = pedir("POST", "/api/plugins", {"accion": "github", "nombre": "https://gitlab.com/a/b"}, tok)
        rc4, x4 = pedir("POST", "/api/plugins", {"accion": "quitar", "nombre": "dado"}, tok)
        comprobar("panel: permitir, quitar y lo que no vale", 0, f"{ok} {rc2} {rc3} {rc4} {[p['nombre'] for p in json.loads(x4)['de_github']]}", 0, ["True 400 400 200 ['super']"])
        rc, x = pedir("GET", "/api/skills?empieza=td", None, tok)
        comprobar("panel: las skills al escribir «/»", 0, x, 0, ["super:tdd"], ["docker"])
        pedir("POST", "/api/claves", {"accion": "nueva", "nombre": "buena", "url": f"{ia.url}/nube/buena/v1", "clave": CL}, tok)
        base = {"modelo": "buena:", "memoria": False}
        rc, x = pedir("POST", "/api/chat", dict(base, mensaje="/super:tdd una calculadora"), tok)
        con = next((u for u in visto if u.startswith("[Instructions of")), "")
        cid = json.loads(re.findall(r"data: (\{.*\"fin\".*\})", x)[-1])["chat"]
        guardado = json.loads(pedir("GET", f"/api/chats/{cid}", None, tok)[1])
        comprobar("panel: «/skill lo que quieras» lleva sus instrucciones y se ve lo escrito", 0, x + con + json.dumps(guardado, ensure_ascii=False)[:3000], 0, ["With «super:tdd»", "HECHO", "Write the tests first: una calculadora", "/super:tdd una calculadora"])
        rc, x = pedir("POST", "/api/chat", dict(base, mensaje="revisa la seguridad de este código", modo="estandar", carpeta=str(datos)), tok)
        comprobar("panel: la IA lee una skill sin pedir permiso", 0, x, 0, ["LEIDA"], ["\"permiso\""])
    finally:
        srv.terminate()
        try: srv.wait(20)
        except subprocess.TimeoutExpired: srv.kill()
        ia.cerrar() if hasattr(ia, "cerrar") else None
        ia_falsa._Manejador.guiones.pop("buena", None)


def con_pantalla(env, pagina):
    """Una pantalla virtual (Xvfb) con Chrome enseñando `pagina`.  Devuelve (env, cerrar) o (None, None)."""
    chrome = shutil.which("google-chrome") or shutil.which("chromium") or shutil.which("chromium-browser")
    if platform.system() != "Linux" or not shutil.which("Xvfb") or not chrome:
        return None, None
    pantalla = ":%d" % (70 + os.getpid() % 9)
    x = subprocess.Popen(["Xvfb", pantalla, "-screen", "0", "1280x800x24"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1.5)
    env = dict(env, DISPLAY=pantalla)
    env.pop("WAYLAND_DISPLAY", None)
    d = pathlib.Path(tempfile.mkdtemp(prefix="cece-vivo-"))
    (d / "p.html").write_text(pagina, encoding="utf-8")
    c = subprocess.Popen([chrome, "--no-sandbox", "--no-first-run", "--disable-gpu", f"--user-data-dir={d / 'perfil'}", "--window-position=0,0", "--window-size=1280,800", f"--app=file://{d / 'p.html'}"],
                         env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)

    def cerrar():
        try: os.killpg(c.pid, 15)
        except OSError: pass
        c.wait()
        x.terminate()
        x.wait()
        shutil.rmtree(d, ignore_errors=True)

    return env, cerrar


def probar_vivo():
    """🎥 El modo en directo: ve cambiar la pantalla, sabe cuándo se queda quieta, espera si mueves el ratón y no guarda fotos."""
    casa = tempfile.mkdtemp(prefix="cece-vivo-")
    env, cerrar = con_pantalla(dict(ENV, CECE_HOME=casa), "<body style='margin:0;font:90px sans-serif'><div id=a>0</div><script>let n = 0; onload = () => { document.title = 'x'; };"
                               "const t = setInterval(() => { document.body.style.background = `hsl(${n * 47}, 80%, 60%)`; a.textContent = ++n; if (n > 80) clearInterval(t); }, 100);</script>")
    if not env:
        return
    try:
        time.sleep(4)
        c, s = prog(["__probar-vivo"], env=env, timeout=60)
        comprobar("en directo: mira la pantalla sin parar, cede el ratón y no guarda fotos", c, s, 0, ["VIVO BIEN"], ["✗"])
    finally:
        cerrar()
        shutil.rmtree(casa, ignore_errors=True)


def probar_charla_panel(modelo):
    """💬 El chat del panel: internet por su cuenta, una respuesta que se corta y sigue sola, la conexión que se va y vuelve,
    parar, y una imagen a un modelo abierto sin visión.  Con el Cece Gigant Model Motor de mentira de arriba."""
    if os.name == "nt":
        return
    import base64, http.client
    casa = pathlib.Path(tempfile.mkdtemp(prefix="cece-panel-"))
    (casa / "m").mkdir()
    for n in ("grande.gguf", "mmproj-F16.gguf"):
        shutil.copy(modelo, casa / "m" / n)
    __import__("borrador_prueba").hacer(modelo, casa / "m" / "dflash-grande.gguf", capas=(1, 2))
    falso = casa / "magnitude"
    falso.write_text(MAGNITUDE_DE_MENTIRA, encoding="utf-8")
    falso.chmod(0o755)
    png_prueba(casa / "foto.png")
    (casa / "web").mkdir()
    (casa / "web" / "p.html").write_text("<html><head><title>P</title></head><body><p>Hola, señor</p>" + "<p>relleno </p>" * 60 + "</body></html>", encoding="utf-8")
    h = functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(casa / "web"))
    h.log_message = lambda *a: None
    web = http.server.ThreadingHTTPServer(("127.0.0.1", 0), h)
    threading.Thread(target=web.serve_forever, daemon=True).start()
    with socket.socket() as x:
        x.bind(("127.0.0.1", 0))
        puerto = x.getsockname()[1]
    env = dict(ENV, CECE_HOME=str(casa / "datos"), CECE_MAGNITUDE=str(falso), CECE_PRUEBA_GPU="1", CECE_PRUEBA_SIN_SITIO="1", MENTIRA_VE="1", CECE_PRUEBA_WEB_LOCAL="1",
               CECE_PRUEBA_CONTEXTO="8192", REGISTRO_MENTIRA=str(casa / "arranques.txt"), NO_PROXY="127.0.0.1", no_proxy="127.0.0.1")
    pantalla, cerrar = con_pantalla(env, "<body style='background:#357;color:#fff;font:60px sans-serif'>Hola</body>")
    env = pantalla or env
    prog(["instalar", str(casa / "m" / "grande.gguf"), "--si"], env=env, timeout=300)
    reg = open(casa / "servir.log", "w+", encoding="utf-8")
    serv = subprocess.Popen([PROGRAMA, "servir", "--port", str(puerto), "--sin-movil", "--sin-color"], env=env, stdout=reg, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)

    def pedir(metodo, ruta, cuerpo=None, token="", timeout=60):
        c = http.client.HTTPConnection("127.0.0.1", puerto, timeout=timeout)
        c.request(metodo, ruta, json.dumps(cuerpo) if cuerpo is not None else None, {"X-Cece-Token": token, "Content-Type": "application/json"})
        return c, c.getresponse()

    def charla(cuerpo, token, hasta=None):
        """Los eventos de una respuesta; con `hasta`, se va (corta la conexión) cuando se cumple."""
        c, r = pedir("POST", "/api/chat", cuerpo, token)
        ev = []
        for l in r:
            if l.startswith(b"data: "):
                ev.append(json.loads(l[6:]))
                if hasta and hasta(ev):
                    break
        c.close()
        return ev

    texto = lambda ev: "".join(e["texto"] for e in ev if e["tipo"] == "texto")
    try:
        token = ""
        for _ in range(80):
            try:
                token = re.search(r'TOKEN\s*=\s*"([^"]+)"', pedir("GET", "/")[1].read().decode()).group(1)
                break
            except OSError:
                time.sleep(0.25)
        ev = charla({"mensaje": f"BUSCA http://127.0.0.1:{web.server_address[1]}/p.html", "nivel": "no"}, token)
        comprobar("panel: abre una página de internet por su cuenta y responde con ella", 0, json.dumps(ev, ensure_ascii=False)[:3000], 0,
                  ['"herramienta"', '"leer_web"', "La página dice: ", "Hola, señor."], ["<tool_call>", "didn't allow"])
        ev = charla({"mensaje": "BUSCA http://a.es", "nivel": "no", "web": False}, token)
        comprobar("panel: con «web» apagado no sale a internet", 0, json.dumps(ev, ensure_ascii=False)[:2000], 0, [], ['"herramienta"'])
        ev = charla({"mensaje": "LARGO", "nivel": "no"}, token)
        comprobar("panel: una respuesta sin sitio sigue sola, sin repetir nada", 0, texto(ev), 0, ["uno dos tres cuatro cinco seis siete ocho nueve diez y ya está."], ["diez cinco", "siete ocho nueve diez cinco"])
        ev = charla({"mensaje": "LENTO", "nivel": "no"}, token, lambda e: len([x for x in e if x["tipo"] == "texto"]) >= 3)
        cid = next(e["chat"] for e in ev if e["tipo"] == "inicio")
        t0 = time.time()
        while time.time() - t0 < 30 and json.loads(pedir("GET", f"/api/chats/{cid}/marcha", token=token)[1].read())["en_marcha"]:
            time.sleep(0.3)
        guardado = json.loads(pedir("GET", f"/api/chats/{cid}", token=token)[1].read())["mensajes"]
        comprobar("panel: se corta la conexión y la respuesta queda entera en el chat", 0, json.dumps(guardado, ensure_ascii=False)[-1500:], 0, ["trozo0 ", "trozo23"])
        parado = []

        def parar(e):
            if not parado and len([x for x in e if x["tipo"] == "texto"]) >= 2:
                parado.append(1)
                pedir("POST", f"/api/chats/{e[0]['chat'] if e[0]['tipo'] == 'inicio' else next(x['chat'] for x in e if x['tipo'] == 'inicio')}/parar", {}, token)[1].read()
            return False

        ev = charla({"mensaje": "LENTO", "nivel": "no"}, token, parar)
        comprobar("panel: el botón de parar la para de verdad", 0, texto(ev) + (" · acabó" if ev[-1]["tipo"] == "fin" else " · sin acabar"), 0, ["trozo1", " · acabó"], ["trozo20"])
        hablado = []

        def hablar(e):
            if not hablado and len([x for x in e if x["tipo"] == "texto"]) >= 2:
                hablado.append(1)
                pedir("POST", f"/api/chats/{next(x['chat'] for x in e if x['tipo'] == 'inicio')}/decir", {"texto": "CAMBIA de idea"}, token)[1].read()
            return False

        ev = charla({"mensaje": "LENTO", "nivel": "no"}, token, hablar)
        comprobar("panel: le hablas a mitad de la respuesta y cambia sobre la marcha", 0, texto(ev) + " " + " ".join(e["tipo"] for e in ev), 0, ["trozo1", "dicho", "vale, cambio"], ["trozo20"])
        if pantalla:
            ev = charla({"mensaje": "¿qué hay en mi pantalla?", "nivel": "no", "vivo": True}, token)
            cid = next(e["chat"] for e in ev if e["tipo"] == "inicio")
            guardado = json.loads(pedir("GET", f"/api/chats/{cid}", token=token)[1].read())
            fotos = [str(x) for x in (casa / "datos").rglob("*") if x.suffix in (".png", ".jpg") and x.is_file()]
            c, r = pedir("GET", "/api/vivo?tras=0", token=token)
            comprobar("panel: en directo ve la pantalla sin sacar fotos", 0, texto(ev) + " " + json.dumps(guardado, ensure_ascii=False)[:1500] + f" · fotos: {fotos} · vivo: {r.status} {r.read()[:4]}", 0,
                      ["veo 1 imagen", "fotos: []", "vivo: 200 b'\\x89PNG'"], ["mem:", '"imagenes"'])
        foto = "data:image/png;base64," + base64.b64encode((casa / "foto.png").read_bytes()).decode()
        ev = charla({"mensaje": "¿qué ves?", "nivel": "no", "imagenes": [foto]}, token)
        comprobar("panel: llega una imagen y el modelo se vuelve a abrir con su visión", 0, json.dumps(ev, ensure_ascii=False)[-1200:] + "\n" + (casa / "arranques.txt").read_text(), 0,
                  ["veo 1 imagen", "sin plain", "vision plain"])
    finally:
        serv.terminate()
        try: serv.wait(20)
        except subprocess.TimeoutExpired: serv.kill()
        reg.seek(0)
        if fallos: print(reg.read()[-5000:])
        reg.close()
        web.shutdown()
        if cerrar: cerrar()
        shutil.rmtree(casa, ignore_errors=True)


def probar_internet():
    """🌐 Buscar en internet, leer páginas y ver imágenes, con un servidor de páginas de mentira y el navegador oculto."""
    png = pathlib.Path(tempfile.mkdtemp(prefix="cece-web-")) / "foto.png"
    png_prueba(png)
    relleno = "<p>" + "Más texto de relleno de la página. " * 20 + "</p>"
    paginas = {
        "/pagina.html": ("text/html; charset=utf-8", ("<!DOCTYPE html><html><head><title>P&aacute;gina ñandú</title><script>var x = '<p>no</p>';</script></head><body>"
                         "<nav>menú de arriba</nav><h1>Hola, se&ntilde;or &mdash; &iquest;qu&eacute; tal? 20 &euro;</h1><ul><li>uno</li><li>dos</li></ul>"
                         "<img src='foto.png' alt='un degradado'>" + relleno + "</body></html>").encode()),
        "/latin.html": ("text/html", ("<html><body><p>Una canción y niño</p>" + relleno + "</body></html>").encode("latin-1")),
        "/js.html": ("text/html; charset=utf-8", ("<html><head><title>App</title></head><body><div id='a'></div><script>setTimeout(function () { document.getElementById('a').textContent = "
                     "'Escrito con JavaScript. '.repeat(30); }, 300);</script></body></html>").encode()),
        "/foto.png": ("image/png", png.read_bytes()),
        "/buscar": ("text/html; charset=utf-8", b"<html><body><article data-testid='ad'><h2><a href='https://anuncio.es'>Anuncio</a></h2></article>"
                    b"<article data-testid='result'><h2><a data-testid='result-title-a' href='https://ejemplo.es/paella'>Paella valenciana</a></h2><div data-result='snippet'>Arroz con pollo</div></article>"
                    b"<article data-testid='result'><h2><a data-testid='result-title-a' href='https://otra.es/'>Otra paella</a></h2><div data-result='snippet'>Con verduras</div></article></body></html>"),
    }

    class Web(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass

        def do_GET(self):
            ruta = self.path.split("?")[0]
            if ruta == "/salto":
                self.send_response(302); self.send_header("Location", "/pagina.html"); self.send_header("Content-Length", "0"); self.end_headers()
                return
            tipo, d = paginas.get(ruta, ("text/plain", b"no"))
            self.send_response(200 if ruta in paginas else 404)
            self.send_header("Content-Type", tipo); self.send_header("Content-Length", str(len(d))); self.end_headers()
            self.wfile.write(d)

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Web)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    base = f"http://127.0.0.1:{srv.server_address[1]}"
    env = dict(ENV, CECE_PRUEBA_WEB_LOCAL="1", CECE_PRUEBA_BUSCADOR=base + "/buscar?q=", CECE_NAVEGADOR_OCULTO="1", NO_PROXY="127.0.0.1,localhost", no_proxy="127.0.0.1,localhost")
    c, s = prog(["__probar-internet", base], env=env, timeout=300)
    comprobar("internet: buscar, leer páginas, imágenes y nada de la red local", c, s, 0, ["INTERNET BIEN"], no_espera=[": MAL"])
    srv.shutdown()


def main():
    global PROGRAMA, ENV
    ap = argparse.ArgumentParser()
    ap.add_argument("--programa")
    ap.add_argument("--repo", default=str(pathlib.Path(__file__).resolve().parent.parent))
    ap.add_argument("--modelos")
    ap.add_argument("--nucleo")
    a = ap.parse_args()
    PROGRAMA = a.programa or buscar_programa()
    repo = pathlib.Path(a.repo).resolve()
    datos = pathlib.Path(tempfile.mkdtemp(prefix="cece prueba é "))
    ENV = dict(os.environ, CECE_HOME=str(datos), PYTHONUTF8="1", PYTHONIOENCODING="utf-8", CECE_SIN_DFLASH="1", CECE_APK_URL="http://127.0.0.1:9")
    ENV.pop("CECE_MODELOS", None)
    ENV.pop("CECE_USUARIO", None)
    print(f"Sistema: {platform.platform()} · {platform.machine()} · Python {platform.python_version()}")
    print(f"Programa: {PROGRAMA}\nDatos: {datos}", flush=True)
    web = Servidor()

    # ------------------------------------------------------------------ órdenes básicas
    p("versión", ["--version"], ["cece-local-ai-run 6."])
    p("ayuda", ["ayuda"], ["plugins new", "Modelos/", "UserAndChats/", "update program", "settings", "--reader", "--mode chat|agent"])
    p("help (English)", ["help"], ["serve", "integrate", "api-keys", "--engine"])
    p("orden desconocida", ["orden-rara"], ["I don't know the command"], rc=1)
    p("perfil 16-32", ["perfil", "16-32", "--prompt", "4096"], ["recommended"])
    p("perfil 5090-128", ["perfil", "5090-128"], ["Kimi"])
    p("catálogo", ["modelos"], ["qwen3.6-35b-a3b", "Any other"])
    p("chats (vacío)", ["chats"], ["Saved chats"])
    p("equipo", ["equipo"], ["CPU", "RAM"], timeout=900)
    c = nombres_en(datos)
    comprobar("carpetas Modelos, UserAndChats y plugins", 0, str(sorted(c)), 0, ["Modelos", "UserAndChats", "plugins"])

    # ------------------------------------------------------------------ ajustes (config), autocompletado y actualizar
    p("config: poner un número", ["config", "contexto", "2048"], ["contexto = 2048"])
    p("config: poner si/no", ["config", "adivino", "NO"], ["adivino = no"])
    p("config: poner con «poner»", ["config", "poner", "motor", "mixto"], ["motor = mixto"])
    p("config: valor que no vale", ["config", "pensar", "mucho"], ["use no,bajo,medio,alto,extra,max,xmax,personalizado"], rc=1)
    p("config: número que no vale", ["config", "hilos", "muchos"], ["number"], rc=1)
    p("config: precisión estricta", ["config", "precision", "estricta"], ["precision = estricta"])
    p("config: precisión que no vale", ["config", "precision", "exacta"], ["normal,estricta"], rc=1)
    p("config: quitar precisión", ["config", "quitar", "precision"], ["is back to the default"])
    p("config: clave que no existe", ["config", "nada", "1"], ["I don't know the setting"], rc=1)
    p("config: ver", ["config"], ["Default settings", "contexto", "2048", "mixto", "config.json"])
    p("config: ver una", ["config", "contexto"], ["2048"])
    p("config: quitar", ["config", "quitar", "adivino"], ["is back to the default"])
    cfg = datos / "UserAndChats" / "config.json"
    try:
        op = json.loads(cfg.read_text(encoding="utf-8")).get("opciones", {})
    except Exception as e:
        op = {"error": str(e)}
    comprobar("config: guardado en UserAndChats/config.json", 0, json.dumps(op), 0, ['"contexto": "2048"', '"motor": "mixto"'], no_espera=["adivino"])
    p("config: reiniciar", ["config", "reiniciar"], ["Factory settings"])
    rc, s = prog(["completar", "bash"])
    comprobar("completar bash", rc, s, 0, ["complete -F _cece_completar", "contexto", "mixto"])
    if not WIN and shutil.which("bash"):
        f = pathlib.Path(tempfile.mkdtemp()) / "c.sh"
        f.write_text(s, encoding="utf-8")
        rc2, s2 = correr(["bash", "-c", f'source "{f}"; COMP_WORDS=(cece config mo); COMP_CWORD=2; _cece_completar; '
                                         f'echo "${{COMPREPLY[@]}}"; COMP_WORDS=(cece chat --leer ""); COMP_CWORD=3; _cece_completar; echo "${{COMPREPLY[@]}}"'])
        comprobar("completar bash: funciona", rc2, s2, 0, ["modelo motor", "ik cece auto"])
    rc, s = prog(["completar", "powershell"])
    comprobar("completar powershell", rc, s, 0, ["Register-ArgumentCompleter", "'cece'", "'mixto'"])
    for nombre, cmd in interprete_ps():
        f = pathlib.Path(tempfile.mkdtemp()) / "completar.ps1"
        f.write_text(s, encoding="utf-8-sig")
        orden = (f"$e = $null; [void][System.Management.Automation.Language.Parser]::ParseFile('{f}', [ref]$null, [ref]$e); "
                 f"if ($e) {{ $e | ForEach-Object {{ 'línea ' + $_.Extent.StartLineNumber + ': ' + $_.Message }}; exit 1 }}; . '{f}'; "
                 f"(TabExpansion2 -inputScript 'cece-local-ai-run config mo' -cursorColumn 27).CompletionMatches | ForEach-Object {{ $_.CompletionText }}")
        rc2, s2 = correr([cmd, "-NoProfile", "-Command", orden], timeout=120)
        comprobar(f"completar powershell: funciona ({nombre})", rc2, s2, 0, ["modelo", "motor"], opcional=True)
    p("actualizar: orden mal escrita", ["actualizar", "xyz"], ["Usage"], rc=1)
    p("actualizar programa (responde que no)", ["actualizar", "programa"], ["Update cece-local-ai-run", "Update now"], entrada="n\n",
      no_espera=["Se abrió", "Descargando"])
    if not a.programa:  # instalado por el instalador: el alias corto
        alias = pathlib.Path(PROGRAMA).parent / "cece.exe" if WIN else pathlib.Path.home() / ".local/bin/cece"
        rc, s = correr([str(alias), "--version"]) if alias.exists() else (1, f"no existe {alias}")
        comprobar("alias cece", rc, s, 0, ["cece-local-ai-run 6."])

    # ------------------------------------------------------------------ ☁️ modelos por API key (servidor falso local)
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
    from ia_falsa import IaFalsa, CLAVE
    ia = IaFalsa()
    env_api = dict(ENV)
    for v in ("OPENAI", "ANTHROPIC", "GEMINI", "MOONSHOT", "DEEPSEEK"):
        env_api[f"{v}_BASE_URL"] = ia.url
        env_api.pop(f"{v}_API_KEY", None)
    env_api.pop("GOOGLE_API_KEY", None)
    env_api.pop("GROQ_API_KEY", None)
    env_api["GROQ_BASE_URL"] = ia.url + "/groq"
    env_api.pop("KIMI_API_KEY", None)

    def api(nombre, args, espera=(), rc=0, entrada="hola\n", no_espera=(), env=None):
        c, s = correr([PROGRAMA] + args + ["--sin-color"], entrada=entrada, timeout=120, env=env or env_api)
        comprobar(nombre, c, s, rc, espera, no_espera)
        return s

    api("claves: sin ninguna", ["claves"], ["openai", "anthropic", "google", "kimi", "deepseek", "groq", "no key"])
    api("chat por API sin clave", ["chat", "openai:gpt-5.5"], ["API key is missing", "keys set openai"], rc=1)
    for prov in ("openai", "anthropic", "google", "kimi", "deepseek", "groq"):
        api(f"claves: poner {prov} (oculta)", ["claves", "poner", prov], ["key saved"], entrada=CLAVE + "\n", no_espera=[CLAVE])
    api("claves: probar", ["claves", "probar", "openai"], ["The OpenAI key works", "sees 2 models"])
    api("claves: modelos de Google", ["claves", "modelos", "google"], ["google:gemini-3.1-pro-preview", "google:gemini-2.5-flash"])
    probar_equipo(ENV)
    probar_agente(env_api)
    probar_navegador(ENV)
    probar_versiones(repo)
    probar_internet()
    probar_vivo()
    probar_mcp(ENV)
    probar_sesiones()
    probar_claves_panel()
    probar_nube()
    probar_ayudantes(pathlib.Path(a.modelos).resolve() / "llama-moe.gguf" if a.modelos else None)
    probar_manos()
    probar_descarga_instalador()
    if a.modelos: probar_nvrtc(pathlib.Path(a.modelos).resolve() / "llama-moe.gguf")
    ojos = [pathlib.Path(a.modelos).resolve() / x for x in ("prueba-moe-F16.gguf", "vision/mmproj-prueba-F32.gguf")] if a.modelos else []
    probar_videos(ojos if ojos and all(x.is_file() for x in ojos) else None)
    probar_movil(env_api, CLAVE)
    if WIN:
        probar_movil_admin(env_api)
    probar_claves_api(env_api)
    # 🎨📁 El agente crea y maneja archivos en cualquier sitio y genera imágenes, PDF, vídeos y voz (y por API, con la de prueba).
    c, s = correr([PROGRAMA, "__probar-generar", "--sin-color"], timeout=600, env=env_api)
    comprobar("agente: archivos y generar (imágenes, PDF, vídeo, voz; por API)", c, s, 0, ["GENERAR BIEN", "✓ archivos: borrar"], ["GENERAR MAL"])
    # Los niveles de esfuerzo llegan traducidos a cada API (el servidor falso repite lo que recibe).
    niveles = [
        ("openai:gpt-5.5", "bajo", "esfuerzo=low"), ("openai:gpt-5.5", "medio", "esfuerzo=medium"), ("openai:gpt-5.5", "alto", "esfuerzo=high"),
        ("openai:gpt-5.5", "extra", "esfuerzo=xhigh"), ("openai:gpt-5.5", "no", "esfuerzo=none"),
        ("anthropic:claude-sonnet-5-5", "medio", "thinking=adaptive presupuesto=None esfuerzo=medium"),
        ("anthropic:claude-sonnet-5-5", "max", "esfuerzo=max"), ("anthropic:claude-sonnet-5-5", "no", "thinking=disabled"),
        ("anthropic:claude-sonnet-4-5", "extra", "thinking=enabled presupuesto=20000"),
        ("google:gemini-3.1-pro-preview", "bajo", "nivel=low"), ("google:gemini-3.1-pro-preview", "alto", "nivel=high"),
        ("google:gemini-2.5-flash", "medio", "presupuesto=4096"),
        ("kimi:kimi-k3", "bajo", "esfuerzo=low"), ("kimi:kimi-k3", "max", "esfuerzo=max"),
        ("deepseek:deepseek-v4-pro", "alto", "esfuerzo=high thinking=enabled"), ("deepseek:deepseek-v4-pro", "no", "thinking=disabled"),
    ]
    niveles += [
        ("groq:openai/gpt-oss-120b", "alto", "esfuerzo=high formato=None tope=None"), ("groq:openai/gpt-oss-120b", "max", "esfuerzo=high"),
        ("groq:openai/gpt-oss-20b", "no", "esfuerzo=low"), ("groq:qwen/qwen3.8-27b", "no", "esfuerzo=none formato=parsed"),
        ("groq:qwen/qwen3.8-27b", "medio", "esfuerzo=medium formato=parsed"), ("groq:qwen/qwen3-vieja", "medio", "esfuerzo=default"),
        ("groq:meta-models/muse-spark-open", "extra", "esfuerzo=xhigh"), ("groq:llama-3.3-70b-versatile", "alto", "esfuerzo=None formato=None"),
    ]
    for modelo, nivel, eco in niveles:
        api(f"API {modelo} --pensar {nivel}", ["chat", modelo, "--pensar", nivel], [eco, "saved"])
    api("API: --pensar personalizado", ["chat", "anthropic:claude-sonnet-4-5", "--entrada", "8000", "--salida", "6000"],
        ["presupuesto=4500"])
    api("API: el modelo no admite max → baja a xhigh", ["chat", "openai:gpt-5.5-sin-max", "--pensar", "max"],
        ["trying «xhigh»", "esfuerzo=xhigh"])
    api("API: razonamiento pasado del nivel → se cierra y responde", ["chat", "deepseek:ds-piensa-mucho", "--pensar", "bajo"],
        ["reasoning closed", "respuesta tras cerrar el razonamiento"])
    api("API: --max se respeta aunque se lo coma el razonamiento", ["chat", "deepseek:ds-piensa-mucho", "--pensar", "alto", "--max", "300"],
        ["raise --max"], no_espera=["reasoning closed"])
    api("API: dos turnos (Kimi recibe su razonamiento)", ["chat", "kimi:kimi-k3"], ["turnos=2 razones=1"], entrada="hola\notra\n")
    api("API: continuar el chat", ["chat", "--continuar", "1"], ["Kimi", "turnos=3 razones=2"], entrada="sigue\n")
    # ☁️ Groq y el modelo de cada empresa.
    g = "groq:openai/gpt-oss-120b"
    api("Groq: el primero, sin decir cuál; dos turnos y la cuenta de tokens", ["chat", "groq"], ["modelo=openai/gpt-oss-120b", "turnos=2", "41 input tokens", "17 output"], entrada="hola\notra\n")
    api("Groq: solo se ven los de chatear", ["claves", "modelo", "groq"], [" 1  llama-3.3-70b-versatile", " 6  qwen/qwen3.8-27b", "gpt-oss-120b  ← now", "from now on, qwen/qwen3.8-27b"],
        entrada="6\n", no_espera=["whisper", "orpheus", "guard", "retirado"])
    api("Groq: usa el elegido", ["chat", "groq", "--pensar", "no"], ["modelo=qwen/qwen3.8-27b"])
    api("Groq: elegirlo por su nombre", ["keys", "model", "groq", g], ["from now on, openai/gpt-oss-120b"])
    api("Groq: --max llega como max_completion_tokens", ["chat", g, "--max", "900"], ["tope=900"])
    api("Groq: no cabe en el minuto con tanta respuesta → pide menos", ["chat", g + "-prueba-minuto"], ["Groq allows 8000 tokens per minute", "eco: groq", "tope="])
    api("Groq: hay que esperar un poco → espera y sigue sola", ["chat", g + "-prueba-espera"], ["waiting 2 s", "eco: groq"], no_espera=["✗"])
    probar_usos()
    probar_descarga_multi()
    probar_comprimir()
    probar_al_dia(repo)
    probar_plugins_github()
    # (sin relevo, para ver lo que dice cada empresa: con él contestaría otra)
    p("nube: quitar el relevo", ["keys", "auto", "failover", "off"], ["failover"])
    api("Groq: la conversación no cabe en el plan → lo explica", ["chat", g + "-prueba-enorme"], ["too big for your plan (8000 tokens per minute)"])
    api("Groq: un modelo que no existe", ["chat", "groq:inventado"], ["does not exist"])
    # 🗜 Compactación (como Hermes Agent): lo antiguo lo resume el modelo y después solo va el último intercambio.
    api("API: /compactar resume lo antiguo", ["chat", "openai:gpt-5.5", "--pensar", "no"],
        ["Chat compacted", "4 messages", "turnos=2"], entrada="uno\ndos\ntres\n/compactar\ncuatro\n",
        no_espera=["respaldo"])
    # 🔁 Un modelo que se queda repitiendo lo mismo: el vigía lo corta y en el historial queda una sola copia.
    api("vigía de bucles: corta al modelo que repite lo mismo y deja una copia", ["chat", "openai:modelo-bucle", "--pensar", "no"],
        ["stopped: it kept repeating", "copias=1"], entrada="hola\nsigue\n", no_espera=["cortada ·"])
    # 🔐 «permissions ask|free|admin»: lo que el agente puede hacer en el equipo (el modelo no cambia).
    p("permisos del agente (ask, free, admin) y programas que se cierran", ["__probar-permisos"], ["PERMISOS BIEN"])
    for v in ("ask", "admin", "free"):
        p(f"config permissions {v}", ["config", "permissions:", v], [f"permissions = {v}"])
    p("config permissions con un valor raro", ["config", "permissions", "quizas"], ["use ask,free,admin"], rc=1)
    p("--permissions con un valor raro", ["chat", "--permissions", "quizas"], ["ask, free or admin"], rc=1)
    p("config quitar permissions", ["config", "quitar", "permissions"], ["back to the default"])
    p("config censure: los modelos no cambian", ["config", "censure:", "no"], ["keeps its original behavior", "permissions ask"], rc=1)
    if not WIN and not (hasattr(os, "geteuid") and os.geteuid() == 0):
        # (sin terminal no hay a quién pedirle la contraseña: no sigue como si nada)
        p("agente con permissions admin sin permiso: no arranca", ["agente", "openai:modelo-agente", "--permissions", "admin"],
          ["administrator permission wasn't given"], rc=1)
    p("optimize (la RAM que no usan los otros programas)", ["optimize"], ["🧹"])
    p("vigía de bucles y del agente (repeticiones, vistas viejas, acciones repetidas)", ["__probar-bucles"], ["BUCLES BIEN"])
    api("API: clave que no vale", ["chat", "openai:gpt-5.5"], ["401", "check the key"], env=dict(env_api, OPENAI_API_KEY="mala"))
    p("nube: volver a poner el relevo", ["keys", "auto", "failover", "on"], ["failover"])
    api("API: con el relevo, si la clave no vale contesta otra empresa (y lo dice)", ["chat", "openai:gpt-5.5"], ["can't answer now (its key isn't valid)", "saved"], env=dict(env_api, OPENAI_API_KEY="mala"), no_espera=["✗"])
    api("API: y con la clave buena, contesta la elegida", ["chat", "openai:gpt-5.5", "--pensar", "no"], ["esfuerzo=none"], no_espera=["can't answer now"])
    # 👁 Imágenes, archivos y la pantalla en el chat (el servidor falso cuenta las imágenes que le llegan de verdad).
    dadj = pathlib.Path(tempfile.mkdtemp(prefix="cece-adj-"))
    png_prueba(dadj / "foto prueba.png")
    (dadj / "notas.txt").write_text("línea uno\nlínea dos\n", encoding="utf-8")
    api("chat: /imagen RUTA pregunta (la imagen llega al modelo)", ["chat", "openai:gpt-5.5", "--pensar", "no"],
        ["foto prueba.png", "imagenes=1"], entrada=f'/imagen "{dadj / "foto prueba.png"}" ¿qué ves?\n/salir\n')
    api("chat: /archivo de texto va dentro del mensaje", ["chat", "openai:gpt-5.5", "--pensar", "no"],
        ["notas.txt", "archivo=sí"], entrada=f"/archivo {dadj / 'notas.txt'}\nresúmelo\n/salir\n")
    api("chat: arrastrar un archivo (ruta suelta) lo adjunta", ["chat", "anthropic:claude-sonnet-5-5", "--pensar", "no"],
        ["foto prueba.png", "imagenes=1"], entrada=f"'{dadj / 'foto prueba.png'}'\n¿qué es?\n/salir\n")
    api("chat: /imagen con un modelo que no ve", ["chat", "deepseek:deepseek-v4-pro", "--pensar", "no"],
        ["can't see images"], entrada=f'/imagen "{dadj / "foto prueba.png"}"\n/salir\n')
    api("chat: /archivo binario se rechaza", ["chat", "openai:gpt-5.5", "--pensar", "no"],
        ["binary file"], entrada=f"/archivo {PROGRAMA}\n/salir\n")
    # 📦 Los archivos que acompañan al modelo (borrador DFlash, MTP suelto, mmproj) no son una cuantización: antes el
    # borrador DFlash de Qwen4 (0,2 GB) se instalaba como si fuera el modelo.
    api("instalar: el borrador DFlash no se toma por el modelo", ["__probar-cuant",
        "dflash-Qwen4-35B-A3B-Q4_K_M.gguf:240357440", "mtp-Qwen4-35B-A3B-Q4_K.gguf:1578429920", "mmproj-F16.gguf:900000000",
        "mmproj-F32.gguf:1800000000", "eagle3-Qwen4-Q8_0.gguf:500000000",
        "UD-IQ2_XXS/Qwen4-35B-A3B-UD-IQ2_XXS-00001-of-00002.gguf:12000000000",
        "UD-IQ2_XXS/Qwen4-35B-A3B-UD-IQ2_XXS-00002-of-00002.gguf:11400000000", "Qwen4-35B-A3B-UD-Q4_K_XL.gguf:36200000000"],
        ["cuant UD-IQ2_XXS 23.4 GB 2 archivo(s)", "cuant UD-Q4_K_XL 36.2 GB", "mmproj=mmproj-F16.gguf"],
        no_espera=["dflash-Qwen4", "cuant Q4_K_M", "cuant Q4_K ", "eagle3", "mtp-Qwen4"])
    x = "D-GSQ-RCO-"
    api("instalar: versiones con casi el mismo nombre no se mezclan", ["__probar-cuant", x + "IQ2_XS-00001-of-00002.gguf:1000000000", x + "IQ2_XS-00002-of-00002.gguf:4000000000",
        x + "IQ2_XS-Engram-Q2_K-00001-of-00002.gguf:1000000000", x + "IQ2_XS-Engram-Q2_K-00002-of-00002.gguf:3000000000", x + "Q2_K-Fast-00001-of-00001.gguf:6000000000",
        "Q2_K-Fast/" + x + "Q2_K-Fast-00001-of-00001.gguf:6000000000", x + "Q2_K.gguf:7000000000", "lora/D-LoRA.gguf:460000000", "D-DSpark.gguf:8000000000"],
        ["cuant IQ2_XS 5.0 GB 2 archivo(s)", "cuant IQ2_XS-ENGRAM-Q2_K 4.0 GB 2 archivo(s)", "cuant Q2_K-Fast 6.0 GB 1 archivo(s) primero=D-", "cuant Q2_K 7.0 GB 1 archivo(s)"],
        no_espera=["LoRA", "DSpark", "cuant GGUF"])
    api("claves: quitar", ["claves", "quitar", "deepseek"], ["key removed"])
    api("API: bench no aplica", ["bench", "openai:gpt-5.5"], ["by API"], rc=1)
    claves = datos / "UserAndChats" / "claves.json"
    if not WIN:
        comprobar("claves.json solo para el usuario", 0, oct(claves.stat().st_mode & 0o777), 0, ["0o600"])

    # ------------------------------------------------------------------ migración desde la versión anterior
    vieja = pathlib.Path(tempfile.mkdtemp(prefix="cece vieja é "))
    (vieja / "modelos" / "x").mkdir(parents=True)
    (vieja / "modelos" / "x" / "m.gguf").write_bytes(b"GGUF")
    (vieja / "chats").mkdir()
    (vieja / "chats" / "20260101-000000-hola.json").write_text('{"id":"20260101-000000-hola","titulo":"hola","mensajes":[]}', encoding="utf-8")
    (vieja / "memoria.json").write_text('{"datos":[{"texto":"me llamo Cece","fecha":"2026-12-09"}]}', encoding="utf-8")
    (vieja / "config.json").write_text("{}", encoding="utf-8")
    rc, s = correr([PROGRAMA, "chats", "--sin-color"], env=dict(ENV, CECE_HOME=str(vieja)))
    n = nombres_en(vieja)
    estado = f"{s}\nen la carpeta: {sorted(n)} · UserAndChats: {sorted(nombres_en(vieja / 'UserAndChats'))}"
    ok_mig = ("Modelos" in n and "modelos" not in n and (vieja / "Modelos" / "x" / "m.gguf").is_file()
              and (vieja / "UserAndChats" / "chats" / "20260101-000000-hola.json").is_file()
              and (vieja / "UserAndChats" / "memoria.json").is_file() and "memoria.json" not in n and "chats" not in n)
    comprobar("migración modelos → Modelos y chats/memoria → UserAndChats", 0 if ok_mig else 1, estado, 0, ["hola"])

    # ------------------------------------------------------------------ plugins de serie
    s = p("plugins: lista", ["plugins"], ["hora_actual", "calcular", "web_resumen", "nota_guardar", "sistema_info"])
    p("plugins: lenguajes", ["plugins", "lenguajes"], ["python", "javascript", "powershell"])
    p("plugin hora", ["plugins", "probar", "hora_actual"], ["20"])
    p("plugin sistema", ["plugins", "probar", "sistema_info"], ["CPU", "RAM"])
    p("plugin calcular", ["plugins", "probar", "calcular", "expresion=(12.5*3)^2 / 7"], ["200.89"])
    p("plugin calcular (rechaza código)", ["plugins", "probar", "calcular", "expresion=rm -rf /"], ["error"], rc=1)
    p("plugin notas: guardar", ["plugins", "probar", "nota_guardar", "texto=comprar pan ñandú"], ["Nota guardada"])
    p("plugin notas: leer", ["plugins", "probar", "notas_leer"], ["comprar pan ñandú"])
    p("plugin web_leer", ["plugins", "probar", "web_leer", "url=" + web.url], ["Hola ñandú", "diez"], no_espera=["var x"])
    p("plugin web_resumen (cadena de 2 lenguajes)", ["plugins", "probar", "web_resumen", "url=" + web.url, "palabras=3"],
      ["palabras", "Prueba Hola ñandú"])

    # Cada versión de cada plugin de serie, con su lenguaje, aunque el programa elegiría otra.
    pl = datos / "plugins"
    ps = interprete_ps()
    sh = (["sh"] if not WIN else ([bash_windows()] if bash_windows() else []))
    argsj = json.dumps({"expresion": "2^10", "texto": "nota ñ desde un script", "url": web.url, "palabras": 2}, ensure_ascii=False)
    env_s = dict(ENV, CECE_ARGS=argsj, CECE_CARPETA_USUARIO=str(datos / "UserAndChats"), CECE_DATOS=str(datos))
    casos = []
    for nombre, cmd in ps:
        base = [cmd, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File"] if WIN else [cmd, "-NoProfile", "-File"]
        casos += [(f"hora.ps1 ({nombre})", base + [str(pl / "hora/hora.ps1")], "{}", ["20"]),
                  (f"calcular.ps1 ({nombre})", base + [str(pl / "calcular/calcular.ps1")], '{"expresion":"(1+2)*3"}', ["9"]),
                  (f"notas.ps1 guardar ({nombre})", base + [str(pl / "notas/notas.ps1"), "guardar"], argsj, ["Nota guardada"]),
                  (f"notas.ps1 leer ({nombre})", base + [str(pl / "notas/notas.ps1"), "leer"], "{}", ["nota ñ desde un script"]),
                  (f"web.ps1 ({nombre})", base + [str(pl / "web/web.ps1")], argsj, ["Hola ñandú"]),
                  (f"recortar.ps1 ({nombre})", base + [str(pl / "web/recortar.ps1")], "uno dos tres cuatro", ["(4 palabras", "uno dos"])]
        if WIN:
            casos.append((f"sistema.ps1 ({nombre})", base + [str(pl / "sistema/sistema.ps1")], "{}", ["CPU", "RAM"]))
    for s_ in sh:
        casos += [("hora.sh", [s_, str(pl / "hora/hora.sh")], "{}", ["20"]),
                  ("calcular.sh", [s_, str(pl / "calcular/calcular.sh")], argsj, ["1024"]),
                  ("notas.sh guardar", [s_, str(pl / "notas/notas.sh"), "guardar"], argsj, ["Nota guardada"]),
                  ("notas.sh leer", [s_, str(pl / "notas/notas.sh"), "leer"], "{}", ["nota ñ desde un script"]),
                  ("recortar.sh", [s_, str(pl / "web/recortar.sh")], "uno dos tres cuatro", ["(4 palabras", "uno dos"])]
        if not WIN:
            casos.append(("sistema.sh", [s_, str(pl / "sistema/sistema.sh")], "{}", ["CPU", "RAM"]))
    if shutil.which("node"):
        casos.append(("calcular.js", ["node", str(pl / "calcular/calcular.js")], argsj, ["1024"]))
    py = sys.executable
    casos += [("calcular.py", [py, str(pl / "calcular/calcular.py")], argsj, ["1024"]),
              ("web.py", [py, str(pl / "web/web.py")], argsj, ["Hola ñandú"])]
    for nombre, cmd, entrada, espera in casos:
        rc, s = correr(cmd, entrada=entrada, env=env_s, timeout=180)
        comprobar("script de serie: " + nombre, rc, s, 0, espera)

    # ------------------------------------------------------------------ 📖 diccionario Engram (para todos los modelos)
    p("engram: estado", ["engram"], ["Engram dictionary", "texts learned"])
    fuente = repo / "src" / "engram.hpp"
    p("engram: aprender un archivo", ["engram", "aprender", str(fuente)], ["1 new file"])
    p("engram: lo ya aprendido se salta", ["engram", "aprender", str(fuente)], ["0 new files"])
    p("engram: aprender una carpeta (sin binarios)", ["engram", "aprender", str(repo / "docs")], ["in the dictionary"])
    p("engram: buscar lo que viene después", ["engram", "buscar", "static Engram & global() {"], ["static Engram e;"])
    p("engram: lo que no sabe", ["engram", "buscar", "qwxz plmk zzzq vvbn trrw"], ["(nothing"], rc=1)
    p("config engram no", ["config", "engram", "no"], ["engram"])
    p("engram: apagado", ["engram"], ["is off"])
    p("config engram si", ["config", "engram", "si"], ["engram"])
    p("engram: borrar", ["engram", "borrar"], ["cleared"])
    p("engram: tras borrar, nada", ["engram", "buscar", "static Engram & global() {"], ["(nothing"], rc=1)

    # ------------------------------------------------------------------ crear plugins (todos los lenguajes que haya)
    p("plugins nuevo (lenguaje por defecto)", ["plugins", "nuevo", "saludo"], ["Plugin created", "plugin.json"])
    p("plugin creado: probar", ["plugins", "probar", "saludo", "texto=hola ñandú"], ["recibió: hola ñandú"])
    s = p("plugins nuevo (nombre repetido)", ["plugins", "nuevo", "saludo"], ["already exists"], rc=1)
    s = prog(["plugins", "lenguajes"])[1]
    hay = [m.group(1) for m in re.finditer(r"✓ (\w+)", s)]
    print("Lenguajes disponibles:", hay, flush=True)
    nombres = {"python": "Python", "javascript": "JavaScript", "typescript": "TypeScript", "powershell": "PowerShell", "bash": "Bash",
               "cmd": "CMD", "ruby": "Ruby", "php": "PHP", "perl": "Perl", "lua": "Lua", "go": "Go", "java": "Java", "rust": "Rust",
               "c": "C", "cpp": "C++"}
    for l in hay:  # cada lenguaje por separado (para saber cuál falla)
        p(f"plantilla {l}: crear", ["plugins", "nuevo", f"solo-{l}", "--lenguajes", l], ["Plugin created"])
        # La de CMD no interpreta el JSON (devuelve la línea entera); las demás sacan «texto».
        espera = ["CMD recibió:", '"texto":"hola ñandú"'] if l == "cmd" else [f"{nombres[l]} recibió: hola ñandú"]
        p(f"plantilla {l}: ejecutar", ["plugins", "probar", f"solo_{l}", "texto=hola ñandú"], espera, timeout=600)
    if len(hay) >= 2:  # y todos juntos en una cadena
        p("cadena de todos los lenguajes: crear", ["plugins", "nuevo", "todos", "--lenguajes", ",".join(hay)], ["Plugin created"])
        p(f"cadena de {len(hay)} lenguajes: ejecutar", ["plugins", "probar", "todos", "texto=ñandú 😀"],
          [nombres[l] + " recibió:" for l in hay] + ["ñandú"], timeout=900)

    # ------------------------------------------------------------------ modelos (con los dos motores)
    if a.modelos:
        m = pathlib.Path(a.modelos).resolve()
        moe, densa, hib, phi = m / "llama-moe.gguf", m / "llama-dense.gguf", m / "qwen3next-moe.gguf", m / "phi3-dense.gguf"
        p("instalar un .gguf propio", ["instalar", str(moe), "--si"], ["Got it"], timeout=900)
        probar_descarga(densa)
        probar_no_cabe(moe)
        probar_graficas(moe)
        probar_graficas_ik(moe)
        probar_discos(moe)
        probar_panel_elegir(moe)
        if (m / "prueba-moe-F16.gguf").is_file():
            probar_dflash(m / "prueba-moe-F16.gguf")
            probar_fast(m / "lmx-qwen35moe-Q4_K_M.gguf")
            probar_ya_leido(m / "lmx-qwen35moe-Q4_K_M.gguf")
            probar_enlaces(m / "prueba-moe-F16.gguf")
            probar_tuneles(m / "prueba-moe-F16.gguf")
        probar_voz()
        probar_charla_panel(moe)
        p("analizar", ["analizar", "llama-moe"], ["Kitchen plan"])
        p("chat, motor propio", ["chat", "llama-moe", "--motor", "cece", "--max", "6", "--sin-revisar"], ["tok/s", "Chat saved"], entrada="hola\n")
        p("chat, llama.cpp", ["chat", "llama-moe", "--motor", "llama", "--max", "6", "--sin-revisar"], ["tok/s"], entrada="hola\n")
        # 💭 Niveles de razonamiento: personalizado (entrada y salida) y cambiar de nivel en el chat.
        p("chat: pensar personalizado", ["chat", "llama-moe", "--motor", "cece", "--max", "4", "--sin-revisar", "--entrada", "1000",
          "--salida", "800"], ["custom: 1000 input tokens and 800 output"], entrada="hola\n")
        p("chat: /pensar max y personalizado", ["chat", "llama-moe", "--motor", "cece", "--max", "4", "--sin-revisar", "--pensar", "bajo"],
          ["low: reasons up to 1024", "Reasoning max: reasons up to 56000", "Reasoning custom"],
          entrada="/pensar max\n/pensar personalizado 2000 3000\nhola\n")
        p("chat, reparto de expertos", ["chat", "llama-moe", "--motor", "cece", "--max", "4", "--sin-revisar", "--expertos-gpu", "2"],
          ["Experts per layer", "tok/s"], entrada="hola\n")
        p("chat: /recordar y /plugins", ["chat", "llama-moe", "--motor", "cece", "--max", "4", "--sin-revisar"], ["Noted", "hora_actual"],
          entrada="/recordar me llamo Cece\n/plugins\n/salir\n")
        comprobar("memoria guardada en UserAndChats", 0 if (datos / "UserAndChats" / "memoria.json").is_file() else 1,
                  str(sorted(nombres_en(datos / "UserAndChats"))), 0)
        p("chats guardados", ["chats"], ["llama-moe"])
        p("continuar un chat", ["chat", "--continuar", "1", "--motor", "cece", "--max", "4", "--sin-revisar"], ["tok/s"], entrada="sigue\n")
        p("bench", ["bench", "llama-moe", "--prompt", "16", "--gen", "4", "--rep", "1", "--sin-revisar"], ["mean"], timeout=900)
        p("arquitectura sin motor propio → llama.cpp", ["instalar", str(phi), "--si"], ["Got it"])
        p("chat phi3 (respaldo llama.cpp)", ["chat", "phi3-dense", "--max", "4", "--sin-revisar"], ["tok/s"], entrada="hola\n")
        dest = datos / "Modelos" / "a mano"
        dest.mkdir(parents=True, exist_ok=True)
        shutil.copy(hib, dest / "qwen3next-moe.gguf")
        p("modelo puesto a mano en Modelos", ["modelos"], ["In the Modelos folder", "qwen3next-moe"])
        p("chat con el modelo puesto a mano (híbrido)", ["chat", "qwen3next-moe", "--motor", "cece", "--max", "4", "--sin-revisar"], ["tok/s"], entrada="hola\n")
        # 🗜️ comprimir: un modelo en float dejado en la carpeta de un modelo del catálogo (Modelos/<id>/F32/) cuenta como instalado
        # y se comprime a 8 bits; el original se queda y el comprimido pasa a ser el instalado.
        dcat = datos / "Modelos" / "qwen3.6-35b-a3b" / "F32"
        dcat.mkdir(parents=True, exist_ok=True)
        shutil.copy(densa, dcat / "Qwen3.6-35B-A3B-F32.gguf")  # llama-dense va en F32
        p("modelo del catálogo puesto en su carpeta", ["modelos"], ["qwen3.6-35b-a3b", "f32"])
        p("comprimir a Q8_0", ["comprimir", "qwen3.6-35b-a3b", "Q8_0", "--si"], ["Compressed", "Q8_0"], timeout=900)
        comprobar("comprimido en Modelos/<id>/Q8_0 y el original sigue",
                  0 if (datos / "Modelos" / "qwen3.6-35b-a3b" / "Q8_0" / "Qwen3.6-35B-A3B-Q8_0.gguf").is_file()
                  and (dcat / "Qwen3.6-35B-A3B-F32.gguf").is_file() else 1,
                  str(sorted(nombres_en(datos / "Modelos" / "qwen3.6-35b-a3b"))), 0)
        p("comprimido instalado", ["modelos"], ["Q8_0"])
        p("comprimir: ya está en esos bits", ["comprimir", str(datos / "Modelos" / "qwen3.6-35b-a3b" / "Q8_0" / "Qwen3.6-35B-A3B-Q8_0.gguf"),
                                               "Q8_0", "--si"], ["doesn't make it smaller"], rc=1)
        p("comprimir: tipo desconocido", ["comprimir", "qwen3.6-35b-a3b", "Q9_9"], ["I can't compress"], rc=1)
        p("comprimir a Q4_K_M", ["comprimir", "qwen3.6-35b-a3b", "Q4_K_M", "--si"], ["Compressed", "Q4_K_M"], timeout=900)
        def huellas(salida):
            return re.findall(r"\s([0-9a-f]{6,16})\s+(cece|ik_llama\.cpp|llama\.cpp|-)\s*$", salida, re.M)
        real = m / "prueba-moe-F16.gguf"  # tokenizador de verdad: el chat va por el motor propio, no por llama.cpp
        if real.is_file():
            p("instalar el MoE de prueba", ["instalar", str(real), "--si"], ["Got it"])
            p("chat con el motor propio (sin pasar a llama.cpp)", ["chat", "prueba-moe-F16", "--motor", "cece", "--max", "8", "--sin-revisar"],
              ["cece's own engine", "tok/s", "Chat saved"], entrada="hola\n", no_espera=["going on with llama.cpp", "sigo con otro motor"])
            p("motor propio: reparto de expertos y plugins", ["chat", "prueba-moe-F16", "--motor", "cece", "--max", "4", "--sin-revisar",
              "--expertos-ram", "6"], ["Experts per layer", "tok/s"], entrada="/plugins\nhola\n", no_espera=["going on with llama.cpp"])
            p("motor propio: continuar con el contexto guardado", ["chat", "--continuar", "1", "--motor", "cece", "--max", "4", "--sin-revisar"],
              ["Context resumed", "tok/s"], entrada="sigue\n")
            # 🗜 Cuando la conversación casi no cabe, se compacta sola (el modelo resume lo antiguo) en vez de olvidarlo.
            largo = " ".join(f"dato{i} es importante para la prueba de compactar" for i in range(25))
            p("motor propio: la conversación se compacta sola", ["chat", "prueba-moe-F16", "--motor", "cece", "--contexto", "2048",
              "--max", "24", "--sin-revisar", "--sin-pensar"], ["Chat compacted", "compaction no. 1"],
              entrada="".join(f"mensaje {i} {largo}\n" for i in range(9)), no_espera=["the message doesn't fit", "were forgotten"], timeout=1800)
            # 🤖 Modo agente con el motor propio (el modelo de prueba no pide herramientas: responde y espera).
            p("motor propio: --modo agente", ["chat", "prueba-moe-F16", "--motor", "cece", "--max", "4", "--sin-revisar", "--modo", "agente"],
              ["Agent mode", "corner", "tok/s", "Chat saved"], entrada="hola\n", no_espera=["doesn't exist"])
            p("motor propio: --modo que no existe", ["chat", "prueba-moe-F16", "--motor", "cece", "--max", "4", "--sin-revisar", "--modo", "raro"],
              ["--mode raro doesn't exist", "tok/s"], entrada="hola\n")
            # 🧠 Con el programa abierto, el contexto del chat que se deja espera en la RAM (no en el disco).
            p("motor propio: al cambiar de chat el contexto espera en la RAM", ["chat", "prueba-moe-F16", "--motor", "cece", "--max", "4",
              "--sin-revisar"], ["Context resumed from RAM", "Chat saved"], entrada="uno\n/nuevo\ndos\n/abrir 2\ntres\n")
            p("motor propio: bench", ["bench", "prueba-moe-F16", "--motor", "cece", "--prompt", "32", "--gen", "8", "--rep", "1", "--sin-revisar"],
              ["own engine", "mean"], timeout=900)
            p("motor propio: escalado con varias conversaciones a la vez", ["bench", "prueba-moe-F16", "--motor", "cece", "--prompt", "16",
              "--gen", "8", "--a-la-vez", "1,3", "--sin-revisar"], ["Scaling", "total tok/s", "Written in"], timeout=900)
            # 🌐 servir: el entorno de IA local entero (API, panel, agentes, documentos, lote continuo)
            probar_servidor("prueba-moe-F16", env_api, CLAVE)
            probar_carga("prueba-moe-F16", env_api)
            p("integrar: Codex", ["integrar", "codex"], ["[model_providers.cece]", 'wire_api = "responses"', "/v1"])
            p("integrar: OpenCode", ["integrar", "opencode"], ["@ai-sdk/openai-compatible", "baseURL"])
            p("integrar: Claude Code", ["integrar", "claude-code"], ["ANTHROPIC_BASE_URL", "ANTHROPIC_AUTH_TOKEN", "cece-claude"])
            # 🔌 integrate --auto (the installer runs it): Codex installed → cece as an extra profile, its default untouched.
            casa = pathlib.Path(tempfile.mkdtemp())
            (casa / ".codex").mkdir()
            (casa / ".codex" / "config.toml").write_text('model = "gpt-5.5"\nmodel_provider = "openai"\n', encoding="utf-8")
            (casa / ".config" / "opencode").mkdir(parents=True)
            (casa / ".config" / "opencode" / "opencode.json").write_text('{"model": "anthropic/claude-sonnet-5-5"}', encoding="utf-8")
            rc, s = correr([PROGRAMA, "integrate", "--auto"], env=dict(ENV, HOME=str(casa), USERPROFILE=str(casa)))
            t = (casa / ".codex" / "config.toml").read_text(encoding="utf-8")
            o = (casa / ".config" / "opencode" / "opencode.json").read_text(encoding="utf-8")
            comprobar("integrate --auto: Codex and OpenCode get cece as an extra option (their default stays)", rc, s + t + o, 0,
                      ["Codex", "OpenCode", "[profiles.cece]", 'model = "gpt-5.5"', 'model_provider = "openai"', '"cece"',
                       '"model": "anthropic/claude-sonnet-5-5"'])
            rc, s = correr([PROGRAMA, "integrate", "--auto"], env=dict(ENV, HOME=str(casa), USERPROFILE=str(casa)))
            comprobar("integrate --auto: a second time changes nothing", rc, s, 0, ["already connected"])

            # 🔀 Motor mixto: ik_llama.cpp lee el prompt y el propio escribe (llama.cpp ya no lee: queda de respaldo).
            # Repetir da lo mismo (la suma de expertos va en orden fijo).
            bench = ["bench", "prueba-moe-F16", "--motor", "cece", "--prompt", "48", "--gen", "16", "--rep", "2", "--sin-revisar", "--sin-especulativa"]
            s_cece = p("mixto: lee el propio", bench + ["--leer", "cece"], ["mean"], timeout=900)
            s_mix = p("mixto: --leer llama ya lee ik_llama.cpp", bench + ["--leer", "llama"], ["ik_llama.cpp reads now", "mean"], timeout=900)
            hc, hm = huellas(s_cece), huellas(s_mix)
            comprobar("mixto: llama.cpp no lee", 0, str(hm), 0, [], no_espera=["'llama.cpp'"])
            comprobar("motor propio: misma salida en cada repetición", 0, str(hc), 0,
                      [] if len(hc) >= 2 and hc[0][0] == hc[1][0] else ["(las huellas cambian)"])
            # 🎯 Precisión estricta: K/V en 16 bits (nunca en 8), pero siguen leyendo ik_llama.cpp y escribiendo el propio.
            b_est = ["bench", "prueba-moe-F16", "--prompt", "32", "--gen", "24", "--rep", "1", "--sin-revisar"]
            p("precisión estricta: sigue el motor propio", b_est + ["--precision", "estricta", "--motor", "cece", "--kv", "q8"],
              ["Strict precision", "K/V memory in 16 bits", "--kv q8 isn't used", "Own engine:", "mean"], timeout=900)
            p("precisión estricta con --motor llama", b_est + ["--precision", "estricta", "--motor", "llama"], ["Strict precision", "mean"],
              no_espera=["Own engine:"], timeout=900)
            p("precisión que no existe", b_est + ["--precision", "rara", "--motor", "cece", "--leer", "cece"], ["doesn't exist", "mean"], timeout=900)
            hay_lector_ik = any((pathlib.Path(PROGRAMA).resolve().parent / n).is_file() for n in ("cece_ik.dll", "libcece_ik.so", "libcece_ik.dylib"))
            # (sin el lector ik_llama.cpp compilado, el motor mixto lee con el propio: lo dice y sigue)
            p("mixto: --motor mixto en el chat", ["chat", "prueba-moe-F16", "--motor", "mixto", "--max", "6", "--sin-revisar", "--verbose",
              "--sin-plugins", "--sin-memoria"], ["Mixed engine", "reads every prompt token", "(por ", "tok/s"] if hay_lector_ik else
              ["isn't built", "tok/s"], entrada="hola, cuéntame algo sobre los gatos y los perros\n")
            # 🔀 Lector ik_llama.cpp (biblioteca aparte junto al programa): lee el prompt y el propio escribe.  Con pesos F16
            # el texto sale igual que si lee el propio.
            carpeta = pathlib.Path(PROGRAMA).resolve().parent
            lib_ik = next((carpeta / n for n in ("cece_ik.dll", "libcece_ik.so", "libcece_ik.dylib") if (carpeta / n).is_file()), None)
            comprobar("lector ik_llama.cpp compilado junto al programa", 0 if lib_ik else 1, str(lib_ik), 0, opcional=True)
            # ⚡ ik_llama.cpp entero (su servidor) para lo que el propio no sabe: aquí los modelos de prueba tienen un
            # tokenizador que ik_llama.cpp no conoce, así que se comprueba que lo intenta y que sigue llama.cpp sin más.
            # 🪟 La app (Windows: WebView2 · Linux: GTK + WebKitGTK · macOS: Cocoa + WKWebView): arranca su motor, responde,
            # solo puede haber una y, al cerrarla, el motor para de forma ordenada (guarda el contexto).
            app = carpeta / ("cece-app.exe" if WIN else "cece-app")
            MAC = platform.system() == "Darwin"
            comprobar("app compilada (cece-app)", 0 if app.is_file() else 1, str(app), 0, opcional=not WIN)
            if app.is_file():
                import urllib.request
                dapp = pathlib.Path(tempfile.mkdtemp(prefix="cece-app-"))
                env_app = dict(ENV, CECE_HOME=str(dapp), CECE_APP_PRUEBA="1")
                orden_app = [str(app), "--puerto", "18799"]
                if not WIN and not MAC and not os.environ.get("DISPLAY") and shutil.which("xvfb-run"):
                    orden_app = ["xvfb-run", "-a", "-s", "-screen 0 1400x900x24"] + orden_app  # (sin pantalla: una virtual)
                pa = subprocess.Popen(orden_app, env=env_app, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
                salida_app = []
                threading.Thread(target=lambda: salida_app.extend(l.decode("utf-8", "replace") for l in pa.stdout), daemon=True).start()
                def salud():
                    try:
                        with urllib.request.urlopen("http://127.0.0.1:18799/health", timeout=3) as r:
                            return r.status == 200 and b'"version"' in r.read()
                    except Exception:
                        return False
                ok = False
                for _ in range(240):
                    if salud():
                        ok = True
                        break
                    if pa.poll() is not None:
                        break
                    time.sleep(0.5)
                registro_app = dapp / "registros" / "app-motor.log"
                comprobar("app: arranca su motor (servir) y responde", 0 if ok else 1,
                          (registro_app.read_text(encoding="utf-8", errors="replace")[-1500:] if registro_app.is_file() else "sin registro")
                          + "\n" + "".join(salida_app)[-1500:], 0)
                if not WIN and ok:
                    time.sleep(3)
                    rc2, s2 = correr([str(app), "--puerto", "18799"], env=env_app, timeout=60)
                    comprobar("app: solo una abierta (la segunda avisa a la primera y se cierra)", rc2, s2, 0, ["is already open"])
                # 🔁 El motor se cierra de golpe (falta de memoria, un fallo): la app lo abre otra vez sola y guarda por qué fue.
                if ok:
                    vida = lambda: json.loads(urllib.request.urlopen("http://127.0.0.1:18799/health", timeout=3).read())["vida"]
                    antes = vida()
                    if WIN:
                        subprocess.run(["powershell", "-NoProfile", "-Command", "Get-CimInstance Win32_Process -Filter \"Name='cece-local-ai-run.exe'\" | "
                                        "Where-Object { $_.CommandLine -like '*servir --puerto 18799*' } | ForEach-Object { Stop-Process -Id $_.ProcessId -Force }"], capture_output=True, timeout=60)
                    else:
                        subprocess.run(["pkill", "-SEGV", "-f", "servir --puerto 18799"], capture_output=True)
                    despues = antes
                    for _ in range(180):
                        time.sleep(0.5)
                        try:
                            despues = vida()
                        except Exception:  # noqa: BLE001
                            continue
                        if despues != antes:
                            break
                    ant = dapp / "registros" / "app-motor-anterior.log"
                    comprobar("app: si el motor se cierra de golpe, lo abre otra vez sola (y guarda por qué fue)", 0 if despues != antes else 1,
                              f"{antes} → {despues}\n" + (ant.read_text(encoding="utf-8", errors="replace")[-400:] if ant.is_file() else "sin registro"), 0,
                              ["the engine closed by itself (", "opened again"])
                    time.sleep(2)
                if WIN:
                    subprocess.run(["taskkill", "/PID", str(pa.pid)], capture_output=True)  # (como cerrar la ventana)
                else:
                    # (como cerrar la ventana; con xvfb-run, a la app que va dentro)
                    subprocess.run(["pkill", "-TERM", "-f", "^" + re.escape(str(app)) + " --puerto 18799"], capture_output=True)
                try:
                    pa.wait(timeout=60)
                except subprocess.TimeoutExpired:
                    if WIN:
                        subprocess.run(["taskkill", "/F", "/T", "/PID", str(pa.pid)], capture_output=True)
                    else:
                        pa.kill()
                parado = False
                for _ in range(60):
                    if not salud():
                        parado = True
                        break
                    time.sleep(0.5)
                txt = registro_app.read_text(encoding="utf-8", errors="replace") if registro_app.is_file() else ""
                comprobar("app: al cerrarla, el motor para de forma ordenada", 0 if parado and "Stopped" in txt and "/api/apagar" in txt else 1,
                          txt[-800:] + "\n" + "".join(salida_app)[-800:], 0)
            srv_ik = carpeta / ("cece-ik-servidor.exe" if WIN else "cece-ik-servidor")
            comprobar("ik_llama.cpp entero compilado junto al programa", 0 if srv_ik.is_file() else 1, str(srv_ik), 0, opcional=True)
            olvidar = lambda: [f.unlink() for f in (datos / "perfiles").glob("*.no.json")]  # (lo que ya vio que un motor no puede abrir)
            olvidar()
            if srv_ik.is_file():
                p("ik entero: lo que el propio no sabe lo intenta ik_llama.cpp y, si no puede, llama.cpp", ["chat", "phi3-dense", "--max", "4",
                  "--sin-revisar", "--sin-plugins", "--sin-memoria"], ["runs it", "going on with llama.cpp", "tok/s"],
                  entrada="hola\n", timeout=600)
                rc, s = correr([PROGRAMA, "chat", "prueba-moe-F16", "--motor", "ik", "--magnitude", "no", "--max", "4", "--sin-revisar",
                                "--sin-plugins", "--sin-memoria", "--sin-color"], entrada="hola\n", env=dict(ENV, CECE_PRUEBA_SIN_SITIO="1"), timeout=600)
                comprobar("ik entero: si el modelo no cabe, sin copiarlo en la RAM", rc, s, 0, ["ik_llama.cpp a65eac8", "from the SSD", "tok/s"])
            import socket, urllib.request
            # 🌋 Cece Gigant Model Motor.  Si no está compilado, --motor magnitude sigue con otro motor.  Su conexión se prueba con uno falso
            # (pruebas/magnitude_falso.py) que se arranca y contesta como su motor; solo en Linux y macOS (en Windows un
            # script no se puede arrancar como un programa).
            srv_mag = carpeta / ("cece-gigant.exe" if WIN else "cece-gigant")
            comprobar("Cece Gigant Model Motor compilado junto al programa", 0 if srv_mag.is_file() else 1, str(srv_mag), 0, opcional=True)
            if not srv_mag.is_file():
                p("magnitude: si no está, sigue otro motor", ["chat", "llama-moe", "--motor", "magnitude-solo", "--max", "4", "--sin-revisar",
                  "--sin-plugins", "--sin-memoria"], ["cece-gigant isn't next to the program", "tok/s"], entrada="hola\n")
            p("magnitude: una arquitectura que no sabe, otro motor", ["chat", "phi3-dense", "--motor", "magnitude-solo", "--max", "4",
              "--sin-revisar", "--sin-plugins", "--sin-memoria"], ["tok/s"], entrada="hola\n", no_espera=["Cece Gigant Model Motor (reads and writes)"])
            if not WIN:
                falso = datos / "magnitude-falso.sh"
                falso.write_text(f'#!/bin/sh\nexec "{sys.executable}" "{repo / "pruebas" / "magnitude_falso.py"}" "$@"\n', encoding="utf-8")
                falso.chmod(0o755)
                olvidar()
                reg = datos / "magnitude-falso.log"
                env_m = dict(ENV, CECE_MAGNITUDE=str(falso), MAGNITUDE_FALSO_REGISTRO=str(reg))
                orden_m = [PROGRAMA, "chat", "llama-moe", "--motor", "magnitude-solo", "--max", "20", "--sin-revisar", "--sin-plugins",
                           "--sin-memoria", "--sin-color", "--pensar", "medio"]
                rc, s = correr(orden_m, entrada="hola magnitude\n/pensar no\notra vez\n", env=env_m, timeout=300)
                comprobar("magnitude: chat (arranca su servidor y le habla)", rc, s, 0,
                          ["Cece Gigant Model Motor (reads and writes)", "magnitude: hola magnitude · esfuerzo=medium", "magnitude: otra vez · esfuerzo=none",
                           "77.0 tok/s"])
                lineas = [json.loads(l) for l in reg.read_text(encoding="utf-8").splitlines()] if reg.is_file() else []
                arr = next((l["arranque"] for l in lineas if "arranque" in l), {})
                pet = next((l["peticion"] for l in lineas if "peticion" in l), {})
                comprobar("magnitude: opciones de arranque", 0, json.dumps(arr, ensure_ascii=False), 0,
                          ['"--served-model": "local"', '"--host": "127.0.0.1"', '"--context-tokens"', '"--cache-dir"', "llama-moe",
                           '"--no-projector": true', '"--telemetry": "off (no traces)"'])
                comprobar("magnitude: la petición (sin interruptores de la plantilla)", 0, json.dumps(pet, ensure_ascii=False), 0,
                          ['"model": "local"', '"reasoning_effort": "medium"', '"stream": true'], no_espera=["chat_template_kwargs"])
                rc, s = correr(orden_m, entrada="hola\n", env=dict(env_m, MAGNITUDE_FALSO_FALLA="1"), timeout=600)
                comprobar("magnitude: si no puede cargarlo, sigue otro motor", rc, s, 0, ["Cece Gigant Model Motor couldn't load the model", "tok/s"])
                olvidar()
                # 🌋 El modo Cece Gigant Model Motor (los tres motores): si cabe en la memoria rápida, ik_llama.cpp lee y el propio
                # escribe; si no cabe, Cece Gigant Model Motor.
                orden_3 = [PROGRAMA, "chat", "prueba-moe-F16", "--motor", "magnitude", "--max", "8", "--sin-revisar", "--sin-plugins",
                           "--sin-memoria", "--sin-color"]
                rc, s = correr(orden_3, entrada="hola\n", env=env_m, timeout=600)
                comprobar("magnitude (los tres): si cabe, ik_llama.cpp lee y el propio escribe", rc, s, 0,
                          ["Cece Gigant Model Motor mode: it fits in fast memory", "own engine", "tok/s"], no_espera=["Cece Gigant Model Motor (reads and writes)"])
                env_s = dict(env_m, CECE_PRUEBA_SIN_SITIO="1")
                orden_3[2] = "llama-moe"
                for motor in ("magnitude", "auto", "mixto", "ik"):  # 🌋 se activa solo, con cualquiera de estos
                    orden_3[4] = motor
                    rc, s = correr(orden_3, entrada="hola\n", env=env_s, timeout=600)
                    comprobar(f"si no cabe, Cece Gigant Model Motor solo (--motor {motor})", rc, s, 0,
                              ["doesn't fit in the free GPU + RAM → Cece Gigant Model Motor mode", "Cece Gigant Model Motor (reads and writes)", "magnitude: hola"])
                orden_3[2], orden_3[4] = "prueba-moe-F16", "cece"  # (pedido a mano: se respeta)
                rc, s = correr(orden_3, entrada="hola\n", env=env_s, timeout=600)
                comprobar("si no cabe, --motor cece se respeta", rc, s, 0, ["own engine", "tok/s"], no_espera=["Cece Gigant Model Motor mode", "Cece Gigant Model Motor (reads"])
                orden_3[4] = "auto"
                rc, s = correr(orden_3 + ["--magnitude", "no"], entrada="hola\n", env=env_s, timeout=600)
                comprobar("si no cabe, con «magnitude no» sigue el propio", rc, s, 0, ["own engine", "tok/s"], no_espera=["Cece Gigant Model Motor mode", "Cece Gigant Model Motor (reads"])
                orden_3[2] = "llama-moe"
                rc, s = correr(orden_3, entrada="hola\n", env=dict(env_s, MAGNITUDE_FALSO_FALLA="1"), timeout=600)
                comprobar("si no cabe y Cece Gigant Model Motor no puede, sigue el propio", rc, s, 0,
                          ["→ Cece Gigant Model Motor mode", "Cece Gigant Model Motor couldn't load the model", "own engine", "tok/s"])
                olvidar()
                orden_3[2] = "prueba-moe-F16"
                rc, s = correr(orden_3, entrada="hola\n", env=env_s, timeout=600)
                comprobar("si no cabe y Cece Gigant Model Motor no sabe la arquitectura, lo dice y sigue el propio", rc, s, 0,
                          ["doesn't fit in the free GPU + RAM and Cece Gigant Model Motor can't run", "the own engine writes, reading from the SSD", "own engine", "tok/s"], no_espera=["Cece Gigant Model Motor (reads"])
                orden_b = [PROGRAMA, "bench", "llama-moe", "--prompt", "16", "--gen", "8", "--rep", "1", "--sin-color"]
                rc, s = correr(orden_b, env=env_s, timeout=600)
                comprobar("si no cabe, bench mide Cece Gigant Model Motor", rc, s, 0, ["→ Cece Gigant Model Motor mode", "Cece Gigant Model Motor (reads and writes)"])
                # Con «servir»: la API local le pasa las peticiones.
                with socket.socket() as so:
                    so.bind(("127.0.0.1", 0))
                    pm = so.getsockname()[1]
                pr = subprocess.Popen([PROGRAMA, "servir", "llama-moe", "--puerto", str(pm), "--sin-revisar",
                                       "--sin-color"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env_s)
                salida_m = []
                threading.Thread(target=lambda: salida_m.extend(l.decode("utf-8", "replace") for l in pr.stdout), daemon=True).start()
                r_m = ""
                try:
                    for _ in range(120):
                        try:
                            with urllib.request.urlopen(f"http://127.0.0.1:{pm}/health", timeout=2) as r:
                                if r.status == 200:
                                    break
                        except Exception:  # noqa: BLE001
                            time.sleep(0.5)
                    q = urllib.request.Request(f"http://127.0.0.1:{pm}/v1/chat/completions", method="POST",
                                               data=json.dumps({"model": "llama-moe", "messages": [{"role": "user", "content": "desde la API"}],
                                                                "max_tokens": 16}).encode(), headers={"Content-Type": "application/json"})
                    with urllib.request.urlopen(q, timeout=300) as r:
                        r_m = r.read().decode("utf-8", "replace")
                except Exception as e:  # noqa: BLE001
                    r_m = f"[{e}]"
                finally:
                    pr.terminate()
                    try:
                        pr.wait(timeout=30)
                    except subprocess.TimeoutExpired:
                        pr.kill()
                comprobar("magnitude: servir (API local → Cece Gigant Model Motor)", 0, r_m + "\n" + "".join(salida_m)[-1500:], 0,
                          ["magnitude: desde la API", "→ Cece Gigant Model Motor mode", "Cece Gigant Model Motor (reads and writes)"])
            # 📖 Diccionario Engram con un modelo: lo que escribió se aprende y, la segunda vez, se le propone (solo borradores
            # del diccionario: --especulativa mtp y el modelo no tiene MTP).  El texto tiene que salir igual.
            def respuesta(t):
                m_ = re.search(r"AI › (.*?)\n\s+[0-9.]+ tok/s", t, re.S)
                return m_.group(1) if m_ else "(sin respuesta)"
            orden_e = ["chat", "prueba-moe-F16", "--motor", "llama", "--max", "60", "--temp", "0", "--especulativa", "mtp",
                       "--contexto", "1024", "--sin-pensar", "--sin-revisar", "--sin-plugins", "--sin-memoria"]
            pregunta = "Cuéntame una historia del faro de Finisterre y sus barcos\n"
            s1 = p("engram: primera respuesta (la aprende)", orden_e, ["tok/s"], entrada=pregunta)
            s2 = p("engram: segunda (se la propone el diccionario)", orden_e, ["tok/s", "guessed"], entrada=pregunta)
            comprobar("engram: el mismo texto con y sin diccionario", 0, respuesta(s1) + "\n---\n" + respuesta(s2), 0,
                      [respuesta(s1)] if respuesta(s1) != "(sin respuesta)" else ["(no salió la primera)"])
            if respuesta(s1) != respuesta(s2):
                comprobar("engram: el mismo texto (iguales)", 1, respuesta(s1) + "\n---\n" + respuesta(s2), 0)
            s3 = p("engram: --sin-engram no propone", orden_e + ["--sin-engram"], ["tok/s"], entrada=pregunta, no_espera=["guessed"])
            if respuesta(s3) != respuesta(s1):
                comprobar("engram: el mismo texto sin diccionario", 1, respuesta(s1) + "\n---\n" + respuesta(s3), 0)
            orden_c = ["chat", "prueba-moe-F16", "--motor", "cece", "--leer", "cece", "--max", "40", "--temp", "0", "--sin-pensar",
                       "--sin-revisar", "--sin-plugins", "--sin-memoria"]
            c1 = p("engram: motor propio con diccionario", orden_c, ["tok/s"], entrada=pregunta)
            c2 = p("engram: motor propio sin diccionario", orden_c + ["--sin-engram"], ["tok/s"], entrada=pregunta)
            if respuesta(c1) != respuesta(c2):
                comprobar("engram: motor propio, el mismo texto", 1, respuesta(c1) + "\n---\n" + respuesta(c2), 0)
            if lib_ik:
                s_ik = p("ik: lee ik_llama.cpp", bench + ["--leer", "ik"], ["Mixed engine: ik_llama.cpp", "mean"], timeout=900)
                hi = huellas(s_ik)
                comprobar("ik: mismo texto que el propio", 0, f"propio {hc} · ik {hi}", 0, [hc[0][0]] if hc else ["(sin huellas del propio)"])
                comprobar("ik: lo leyó ik_llama.cpp", 0, str(hi), 0, ["ik_llama.cpp"], no_espera=["'cece'"])
                p("ik: chat de dos turnos (pasa la memoria entre motores)", ["chat", "prueba-moe-F16", "--motor", "cece", "--leer", "ik", "--max", "40",
                  "--sin-revisar", "--verbose", "--sin-plugins", "--sin-memoria"], ["por ik_llama.cpp", "tok/s"], no_espera=["no pudo leer"],
                  entrada="hola, cuéntame algo sobre los gatos y los perros, con detalle y en varias frases largas\ny ahora sobre los pájaros\n")
                p("ik: --leer auto lo usa", ["chat", "prueba-moe-F16", "--motor", "cece", "--max", "6", "--sin-revisar", "--sin-plugins",
                  "--sin-memoria"], ["ik_llama.cpp", "tok/s"], entrada="hola\n")
                rc, s = correr([PROGRAMA, "chat", "prueba-moe-F16", "--motor", "cece", "--leer", "ik", "--max", "6", "--sin-revisar",
                                "--sin-color", "--sin-plugins", "--sin-memoria"], entrada="hola\n", env=dict(ENV, CECE_SIN_IK="1"))
                comprobar("ik: sin la biblioteca, lee el propio (nunca llama.cpp)", rc, s, 0, ["--leer ik", "the own engine reads", "tok/s"],
                          no_espera=["lee llama.cpp"])
                # Lo normal (sin --leer): ik_llama.cpp lee TODOS los tokens del prompt, también un «hola», y el propio escribe.
                p("ik por defecto: lee también los mensajes cortos", ["chat", "prueba-moe-F16", "--motor", "cece", "--max", "6", "--sin-revisar",
                  "--verbose", "--sin-plugins", "--sin-memoria"], ["ik_llama.cpp reads every prompt token", "(por ik_llama.cpp)", "tok/s"],
                  entrada="hola\n")
                comprobar("ik: comprobado con el modelo (perfiles/*.ik)", 0,
                          (datos / "perfiles" / "prueba-moe-F16.ik").read_text(encoding="utf-8")
                          if (datos / "perfiles" / "prueba-moe-F16.ik").is_file() else "(no está)", 0, ['"ok": true'])
            p("config motor mixto se aplica", ["config", "motor", "mixto"], ["motor = mixto"])
            # ⚡ Las CPU sin AVX-512 (Ryzen hasta Zen 3, Intel N100/N150): los núcleos de filas AVX2, con y sin especulativa.
            e_avx2 = dict(ENV, CECE_SIN_AVX512="1")
            h = {}
            for con in ("ngram", "no"):
                c_, s_ = correr([PROGRAMA, "bench", "prueba-moe-F16", "--motor", "cece", "--leer", "cece", "--prompt", "48", "--gen", "24", "--rep", "2",
                                 "--sin-revisar", "--sin-color", "--especulativa", con], timeout=600, env=e_avx2)
                h[con] = re.findall(r"\b[0-9a-f]{16}\b", s_)
            comprobar("motor propio sin AVX-512: el mismo texto con y sin especulativa", 0 if h["ngram"] and set(h["ngram"]) == set(h["no"]) else 1, str(h), 0)
            p("config aplicada en bench", ["bench", "prueba-moe-F16", "--prompt", "32", "--gen", "4", "--rep", "1", "--sin-revisar"],
              ["Mixed engine"] if hay_lector_ik else ["isn't built", "mean"], timeout=900)
            p("config: lo de la orden manda", ["bench", "prueba-moe-F16", "--prompt", "32", "--gen", "4", "--rep", "1", "--sin-revisar",
              "--motor", "cece", "--leer", "cece"], ["mean"], no_espera=["Mixed engine"], timeout=900)
            p("config reiniciar (2)", ["config", "reiniciar"], ["Factory settings"])
            # 🔮 Adivino (con la cocina de expertos a la fuerza): dice cuánto acierta, temprano y afinado.
            p("adivino: estadísticas", ["bench", "prueba-moe-F16", "--motor", "cece", "--leer", "cece", "--prompt", "16", "--gen", "24", "--rep", "1",
              "--sin-revisar", "--sin-especulativa", "--ram-expertos", "0.01"], ["predictor per token", "refined", "mean"], timeout=900)
        # ⚡ Híbrido (capas DeltaNet recurrentes + atención) con tokenizador de verdad: la especulativa va sola también
        # aquí (al fallar, el estado recurrente vuelve atrás) y el texto es el mismo que sin ella.
        hibr = m / "hibrido-prueba-F16.gguf"
        if hibr.is_file():
            p("instalar el híbrido de prueba", ["instalar", str(hibr), "--si"], ["Got it"])
            bench_h = ["bench", "hibrido-prueba-F16", "--motor", "cece", "--prompt", "48", "--gen", "48", "--rep", "1", "--sin-revisar"]
            s_con = p("híbrido: especulativa activada sola", bench_h, ["speculative yes", "mean"], timeout=900)
            s_sin = p("híbrido: sin especulativa", bench_h + ["--sin-especulativa"], ["speculative no", "mean"], timeout=900)
            hc, hs = huellas(s_con), huellas(s_sin)
            comprobar("híbrido: mismo texto con y sin especulativa", 0, f"con {hc} · sin {hs}", 0,
                      [hs[0][0]] if hs else ["(sin huellas)"])
            p("híbrido: chat de dos turnos con el motor propio", ["chat", "hibrido-prueba-F16", "--motor", "cece", "--max", "24",
              "--sin-revisar", "--sin-plugins", "--sin-memoria"], ["cece's own engine", "tok/s"],
              entrada="uno dos tres uno dos tres\notra vez\n", no_espera=["going on with llama.cpp", "sigo con otro motor", "no pudo leer"])
            # Con capas recurrentes, ik_llama.cpp se comprueba contra el propio antes de usarlo: con este modelo de prueba
            # no calcula igual (sus pesos son al azar), así que lee el propio y lo dice sin alarma.
            p("híbrido: ik comprobado antes de usarlo", ["bench", "hibrido-prueba-F16", "--motor", "cece", "--prompt", "32", "--gen", "4",
              "--rep", "1", "--sin-revisar"], ["mean"], no_espera=["⚠", "no pudo leer"], timeout=900)
        p("usar", ["usar", "llama-moe"], ["Default model"])
        p("desinstalar", ["desinstalar", "phi3-dense", "--si"], ["Uninstalled"])
        if a.nucleo:
            nucleo = None
            for c in pathlib.Path(a.nucleo).rglob("nucleo-prueba*"):
                if c.is_file() and c.suffix in ("", ".exe"):
                    nucleo = c
                    break
            if not nucleo:
                comprobar("herramienta nucleo-prueba compilada", 1, f"no está en {a.nucleo}", 0)
            for nom in ("llama-dense", "llama-moe", "mistral3-dense", "qwen3next-moe"):
                if nucleo and (m / f"ref-{nom}.bin").is_file():
                    rc, s = correr([str(nucleo), str(m / f"{nom}.gguf"), str(m / f"ref-{nom}.bin")], timeout=600)
                    comprobar(f"núcleo = llama.cpp ({nom})", rc, s, 0, ["IGUAL"])
            # 🔁 Los turnos de la gráfica y la RAM: Rust y C++ deciden exactamente lo mismo.
            if nucleo:
                rc, s = correr([str(nucleo), "--turnos"], timeout=600)
                comprobar("turnos: Rust = C++", rc, s, 0, ["IGUAL"], no_espera=["DISTINTO"])
                comprobar("turnos: compilados en Rust", 0, s, 0, ["(Rust)"], opcional=True)
            # 🚦 Lote continuo: varias conversaciones juntas dan lo mismo que cada una sola.
            for nom in ("prueba-moe-F16", "llama-moe", "hibrido-prueba-F16", "qwen3next-moe"):
                if nucleo and (m / f"{nom}.gguf").is_file():
                    rc, s = correr([str(nucleo), str(m / f"{nom}.gguf"), "--lote-igual"], timeout=600)
                    comprobar(f"lote continuo = de una en una ({nom})", rc, s, 0, ["IGUAL"], no_espera=["DISTINTO"])
            # 🧠 La memoria K/V comprimida (8 y 16 bits) da casi los mismos números que en float, también con cada juego de núcleos.
            for nom in ("llama-dense", "prueba-moe-F16", "hibrido-prueba-F16", "qwen3next-moe"):
                for sin in ({}, {"CECE_SIN_AVX512": "1"}, {"CECE_SIN_AVX512": "1", "CECE_SIN_AVX2": "1"}):
                    if nucleo and (m / f"{nom}.gguf").is_file():
                        rc, s = correr([str(nucleo), str(m / f"{nom}.gguf"), "--kv-igual"], env=dict(os.environ, **sin), timeout=600)
                        comprobar(f"memoria K/V comprimida ({nom}{' '.join([''] + list(sin))})", rc, s, 0, ["BIEN"], no_espera=["DISTINTA"])
            # ⚡ El borrador propio no deja huella en la caché (MoE normal y MoE con MLA si está).
            for nom in ("prueba-moe-F16", "llama-moe"):
                if nucleo and (m / f"{nom}.gguf").is_file():
                    rc, s = correr([str(nucleo), str(m / f"{nom}.gguf"), "--borrador-igual"], timeout=600)
                    comprobar(f"borrador propio sin huella ({nom})", rc, s, 0, ["IGUAL"], no_espera=["DISTINTO"])
            # ⚡ La escritura especulativa no cambia el texto (voraz y al azar con la misma semilla; también con el
            # borrador propio en cada token).
            charla = next((c for c in pathlib.Path(a.nucleo).rglob("charla-prueba*") if c.is_file() and c.suffix in ("", ".exe")), None)
            if charla and (m / "prueba-moe-F16.gguf").is_file():
                rc, s = correr([str(charla), str(m / "prueba-moe-F16.gguf"), "--especulativa-igual"], timeout=600)
                comprobar("especulativa: mismo texto con y sin", rc, s, 0, ["IGUAL"], no_espera=["DISTINTO"])
            if charla and (m / "hibrido-prueba-F16.gguf").is_file():
                rc, s = correr([str(charla), str(m / "hibrido-prueba-F16.gguf"), "--especulativa-igual"], timeout=600)
                comprobar("especulativa con capas recurrentes: mismo texto con y sin", rc, s, 0, ["IGUAL"], no_espera=["DISTINTO"])
            # 👁 Visión con llama.cpp (modo agente): una imagen entra en el prompt con el proyector (mmproj) del modelo, lo
            # leído con la imagen se reutiliza en el turno siguiente y repetir da lo mismo.
            mmproj = m / "vision" / "mmproj-prueba-F32.gguf"
            if mmproj.is_file() and (m / "prueba-moe-F16.gguf").is_file():
                dv = pathlib.Path(tempfile.mkdtemp(prefix="cece-vision-"))
                shutil.copy(m / "prueba-moe-F16.gguf", dv)
                shutil.copy(mmproj, dv)
                png_prueba(dv / "captura.png")
                p("visión: llama.cpp lee capturas con el mmproj del modelo", ["__probar-vision", str(dv / "prueba-moe-F16.gguf"),
                  str(dv / "captura.png")], ["mmproj: mmproj-prueba-F32.gguf", "ve imágenes: sí", "VISIÓN BIEN"], timeout=600)
                # Un modelo con visión que el motor propio sabe ejecutar: escribe el propio (lee ik_llama.cpp), sin ver;
                # con «vision si», lo calcula un motor que ve.
                p("visión auto: escribe el motor propio", ["chat", str(dv / "prueba-moe-F16.gguf"), "--max", "4", "--sin-revisar",
                  "--sin-plugins", "--sin-memoria"], ["It has vision", "own engine", "tok/s"], entrada="hola\n", no_espera=["With vision"],
                  timeout=600)
                p("visión si: lo calcula un motor que ve", ["chat", str(dv / "prueba-moe-F16.gguf"), "--max", "4", "--sin-revisar",
                  "--sin-plugins", "--sin-memoria", "--vision", "si"], ["With vision", "tok/s"], entrada="hola\n",
                  no_espera=["cece's own engine"], timeout=600)
            # 🚦 Lote de conversaciones: el mismo texto que Charla de una en una, y un prompt que empieza como el de otra
            # conversación copia su caché K/V en vez de volver a leerlo (con capas recurrentes no se copia: no se puede).
            if charla and (m / "prueba-moe-F16.gguf").is_file():
                rc, s = correr([str(charla), str(m / "prueba-moe-F16.gguf"), "--lote-igual"], timeout=600)
                comprobar("lote de conversaciones = Charla, con prefijo compartido", rc, s, 0, ["IGUAL", "tokens copiados"], no_espera=["DISTINTO", ": 0 tokens copiados"])
            if charla and (m / "hibrido-prueba-F16.gguf").is_file():
                rc, s = correr([str(charla), str(m / "hibrido-prueba-F16.gguf"), "--lote-igual"], timeout=600)
                comprobar("lote de conversaciones = Charla (capas recurrentes)", rc, s, 0, ["IGUAL"], no_espera=["DISTINTO"])
            # ⚡ Núcleo de filas (AVX-512) = núcleos de ggml, con los pesos comprimidos de antes (Q8_0 y Q4_K_M: Q4_K y Q6_K).
            # Sin AVX-512 no hay nada que comparar y lo dice.
            for cuant in ("Q8_0", "Q4_K_M"):
                f = datos / "Modelos" / "qwen3.6-35b-a3b" / cuant / f"Qwen3.6-35B-A3B-{cuant}.gguf"
                if nucleo and f.is_file():
                    rc, s = correr([str(nucleo), str(f), "--comparar-nucleos"], timeout=600)
                    comprobar(f"núcleo de filas = ggml ({cuant})", rc, s, 0, ["núcleo de filas"], no_espera=["DISTINTO"])

    # Windows PowerShell 5.1 lee un .ps1 sin BOM como Windows-1252: un «✓» o una «—» llevan dentro un byte que allí es una comilla doble.
    malas = []
    for f in sorted(repo.glob("*.ps1")):
        b = f.read_bytes()
        if b.startswith(b"\xef\xbb\xbf"): continue
        malas += [f"{f.name}:{n}" for n, l in enumerate(b.split(b"\n"), 1) if not l.strip().startswith(b"#") and re.search(rb"[\x84\x93\x94]", l)]
    comprobar("los .ps1 se leen bien en Windows PowerShell 5.1", 0, f"malas {malas}", 0, ["malas []"])

    # ------------------------------------------------------------------ sintaxis de todos los .ps1
    for nombre, cmd in ps:
        for f in sorted(list(repo.glob("*.ps1")) + list(repo.glob("plugins/*/*.ps1")) + list(repo.glob("plantillas/*.ps1"))):
            orden = (f"$e = $null; [void][System.Management.Automation.Language.Parser]::ParseFile('{f}', [ref]$null, [ref]$e); "
                     f"if ($e) {{ $e | ForEach-Object {{ 'línea ' + $_.Extent.StartLineNumber + ': ' + $_.Message }}; exit 1 }} else {{ 'sin errores' }}")
            rc, s = correr([cmd, "-NoProfile", "-Command", orden], timeout=120)
            comprobar(f"sintaxis {f.relative_to(repo)} ({nombre})", rc, s, 0, ["sin errores"])

    print(f"\n{hechas} pruebas · {len(fallos)} fallos · {len(avisos)} avisos", flush=True)
    if fallos:
        anotar("error", f"{len(fallos)} de {hechas} pruebas fallaron en {platform.system()}: " + ", ".join(fallos))
        sys.exit(1)
    anotar("notice", f"{hechas} pruebas correctas en {platform.system()} {platform.machine()}")


if __name__ == "__main__":
    main()
