"""Servidor falso de OpenAI, Anthropic, Google, Kimi y DeepSeek para probar el chat por API sin internet ni gastar.

Responde en continuo (SSE) como cada API y repite lo que le llegó («eco: …»), así la prueba ve qué esfuerzo, thinking o
tope mandó el programa.  Modelos especiales:
  · «…-sin-max»:      rechaza reasoning_effort/effort = max (como un modelo que no lo admite) → el programa baja a xhigh.
  · «…-piensa-mucho»: razona sin parar (más de lo que deja el nivel) → el programa corta y pide la respuesta.
Uso desde probar.py:  ia = IaFalsa(); ia.url → http://127.0.0.1:PUERTO
"""
import tempfile
import base64, http.server, json, os, re, struct, threading, time, zlib

CLAVE = "clave-prueba"


def _adjuntos_openai(mensajes):
    """📎 Lo que llegó adjunto: imágenes de verdad (data:image/…;base64, que se puedan decodificar y empiecen como un PNG o
    un JPEG) y archivos de texto metidos en el mensaje.  Vacío si no hay nada (así los ecos de siempre no cambian)."""
    import base64
    imgs, archivo = 0, False
    for x in mensajes:
        cont = x.get("content")
        if isinstance(cont, str):
            archivo = archivo or "📎 Archivo" in cont or "📎 File" in cont
            continue
        for p in cont or []:
            if not isinstance(p, dict):
                continue
            if p.get("type") == "text":
                archivo = archivo or "📎 Archivo" in (p.get("text") or "") or "📎 File" in (p.get("text") or "")
            if p.get("type") == "image_url":
                url = (p.get("image_url") or {}).get("url", "")
                if url.startswith("data:image/") and ";base64," in url:
                    d = base64.b64decode(url.split(",", 1)[1])
                    if d[:8] == b"\x89PNG\r\n\x1a\n" or d[:3] == b"\xff\xd8\xff":
                        imgs += 1
    return (f" imagenes={imgs}" if imgs else "") + (" archivo=sí" if archivo else "")


class _Manejador(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def log_message(self, *a):
        pass

    def _clave_ok(self):
        h = self.headers
        k = h.get("x-api-key") or h.get("x-goog-api-key") or (h.get("Authorization") or "").replace("Bearer ", "")
        return k == CLAVE

    def _json(self, codigo, obj):
        b = json.dumps(obj).encode()
        self.send_response(codigo)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        self.wfile.write(b)

    def _sse(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.end_headers()

    def _dato(self, obj, evento=None):
        t = (f"event: {evento}\n" if evento else "") + "data: " + json.dumps(obj) + "\n\n"
        self.wfile.write(t.encode())
        self.wfile.flush()

    def do_GET(self):
        if not self._clave_ok():
            return self._json(401, {"error": {"message": "Incorrect API key provided"}})
        if self.path.startswith("/models") or self.path.startswith("/v1/models"):
            if "pageSize" in self.path:
                return self._json(200, {"models": [{"name": "models/gemini-3.1-pro-preview"}, {"name": "models/gemini-2.5-flash"}]})
            return self._json(200, {"data": [{"id": "modelo-a"}, {"id": "modelo-b"}]})
        self._json(404, {"error": {"message": "no existe"}})

    def do_POST(self):
        n = int(self.headers.get("Content-Length") or 0)
        cuerpo = json.loads(self.rfile.read(n) or b"{}")
        if not self._clave_ok():
            return self._json(401, {"error": {"message": "invalid x-api-key", "type": "authentication_error"}})
        try:
            if self.path.endswith("/chat/completions"):
                self._openai(cuerpo)
            elif self.path.endswith("/messages"):
                self._anthropic(cuerpo)
            elif ":streamGenerateContent" in self.path:
                self._google(cuerpo, self.path.split("/models/")[1].split(":")[0])
            elif self.path.endswith("/images/generations"):  # 🎨 imagen (OpenAI)
                self._json(200, {"created": 0, "data": [{"b64_json": base64.b64encode(_png_falso()).decode()}]})
            elif ":generateContent" in self.path:  # 🎨 imagen (Gemini)
                ok = (cuerpo.get("generationConfig") or {}).get("imageConfig", {}).get("aspectRatio") == "16:9"
                self._json(200, {"candidates": [{"content": {"parts": [{"inlineData": {"mimeType": "image/png",
                                                                                      "data": base64.b64encode(_png_falso() if ok else b"mal").decode()}}]}}]})
            elif self.path.endswith("/audio/speech"):  # 🔊 voz (OpenAI)
                b = b"ID3" + bytes(64) if cuerpo.get("response_format") == "mp3" and cuerpo.get("input") else b""
                self.send_response(200 if b else 400)
                self.send_header("Content-Type", "audio/mpeg")
                self.send_header("Content-Length", str(len(b)))
                self.end_headers()
                self.wfile.write(b)
            else:
                self._json(404, {"error": {"message": "ruta desconocida"}})
        except (BrokenPipeError, ConnectionResetError):
            pass  # el programa cortó (razonamiento pasado de presupuesto o Ctrl+C)

    # ------------------------------------------------------------------ OpenAI, Kimi y DeepSeek
    def _openai(self, c):
        m = c.get("model", "")
        esf = c.get("reasoning_effort")
        if esf == "max" and "sin-max" in m:
            return self._json(400, {"error": {"message": "Unsupported value: 'max' is not supported with this model.", "param": "reasoning_effort"}})
        sistema = next((x["content"] for x in c.get("messages", []) if x.get("role") == "system"), "")
        cierre = "[Nota del sistema]" in sistema or "[System note]" in sistema
        piensa = (c.get("thinking") or {}).get("type", "enabled" if esf else "disabled") == "enabled"
        tope = c.get("max_completion_tokens") or c.get("max_tokens")
        turnos = sum(1 for x in c.get("messages", []) if x.get("role") == "user")
        razones = sum(1 for x in c.get("messages", []) if x.get("reasoning_content"))
        self._sse()
        if piensa and not cierre:
            veces = 3000 if "piensa-mucho" in m else 3
            corto = "piensa-mucho" in m and tope and tope <= 1000  # (--max: el tope se acaba mientras aún razona)
            for i in range(tope // 4 if corto else veces):
                self._dato({"choices": [{"index": 0, "delta": {"reasoning_content": f"pienso {i}. "}}]})
            if corto:
                self._dato({"choices": [{"index": 0, "delta": {}, "finish_reason": "length"}]})
                self._dato({"choices": [], "usage": {"prompt_tokens": 11, "completion_tokens": tope}})
                self.wfile.write(b"data: [DONE]\n\n")
                return
        eco = f"eco: modelo={m} esfuerzo={esf} thinking={(c.get('thinking') or {}).get('type')} tope={tope} turnos={turnos} razones={razones}"
        eco += _adjuntos_openai(c.get("messages", []))
        if cierre:
            eco = "respuesta tras cerrar el razonamiento"
        if "herramienta" in m:
            eco = _con_herramienta(sistema, c.get("messages", []))
        if "modelo-admin" in m:  # una orden de administrador; al final, cuenta lo que le devolvió
            v = [_texto(x.get("content")) for x in c.get("messages", []) if x.get("role") == "user"]
            if "<tool_response>" in v[-1]:
                eco = "terminado · " + v[-1].split("<tool_response>")[-1].split("</tool_response>")[0].strip().replace("\n", " ")
            else:
                eco = '<tool_call>\n{"name": "terminal", "arguments": {"orden": "id -u", "admin": true}}\n</tool_call>'
        if "modelo-agente" in m:
            eco = _agente(sistema, c.get("messages", []))
        if "modelo-bucle" in m:
            # 🔁 Se queda repitiendo la misma frase (el vigía tiene que cortarlo); en el turno siguiente dice cuántas
            # copias le quedaron en el historial.
            frase = "Pulso Guardar otra vez para ver si funciona. "
            copias = sum(_texto(x.get("content")).count(frase.strip()) for x in c.get("messages", []) if x.get("role") == "assistant")
            if turnos >= 2:
                eco = f"copias={copias}"
            else:
                try:
                    self._dato({"choices": [{"index": 0, "delta": {"content": "Empiezo. "}}]})
                    for _ in range(400):
                        self._dato({"choices": [{"index": 0, "delta": {"content": frase}}]})
                        time.sleep(0.005)
                    self._dato({"choices": [{"index": 0, "delta": {}, "finish_reason": "stop"}]})
                    self.wfile.write(b"data: [DONE]\n\n")
                except (BrokenPipeError, ConnectionResetError, OSError):
                    pass
                return
        for trozo in (eco[: len(eco) // 2], eco[len(eco) // 2:]):
            self._dato({"choices": [{"index": 0, "delta": {"content": trozo}}]})
        self._dato({"choices": [{"index": 0, "delta": {}, "finish_reason": "stop"}]})
        self._dato({"choices": [], "usage": {"prompt_tokens": 11, "completion_tokens": 22, "completion_tokens_details": {"reasoning_tokens": 7}}})
        self.wfile.write(b"data: [DONE]\n\n")

    # ------------------------------------------------------------------ Anthropic
    def _anthropic(self, c):
        m = c.get("model", "")
        esf = (c.get("output_config") or {}).get("effort")
        if esf == "max" and "sin-max" in m:
            return self._json(400, {"type": "error", "error": {"type": "invalid_request_error", "message": "output_config.effort: 'max' is not supported for this model"}})
        th = c.get("thinking") or {}
        cierre = "[Nota del sistema]" in (c.get("system") or "") or "[System note]" in (c.get("system") or "")
        self._sse()
        self._dato({"type": "message_start", "message": {"usage": {"input_tokens": 15, "output_tokens": 1}}}, "message_start")
        if th.get("type") in ("enabled", "adaptive") and not cierre:
            self._dato({"type": "content_block_start", "index": 0, "content_block": {"type": "thinking", "thinking": ""}}, "content_block_start")
            veces = 3000 if "piensa-mucho" in m else 2
            for i in range(veces):
                self._dato({"type": "content_block_delta", "index": 0, "delta": {"type": "thinking_delta", "thinking": f"pienso {i}. "}}, "content_block_delta")
        eco = f"eco: modelo={m} thinking={th.get('type')} presupuesto={th.get('budget_tokens')} esfuerzo={esf} tope={c.get('max_tokens')} temp={c.get('temperature')}"
        imgs = sum(1 for x in c.get("messages", []) if isinstance(x.get("content"), list)
                   for b in x["content"] if isinstance(b, dict) and b.get("type") == "image" and (b.get("source") or {}).get("data"))
        if imgs:
            eco += f" imagenes={imgs}"
        if cierre:
            eco = "respuesta tras cerrar el razonamiento"
        self._dato({"type": "content_block_delta", "index": 1, "delta": {"type": "text_delta", "text": eco}}, "content_block_delta")
        self._dato({"type": "message_delta", "delta": {"stop_reason": "end_turn"}, "usage": {"output_tokens": 33}}, "message_delta")
        self._dato({"type": "message_stop"}, "message_stop")

    # ------------------------------------------------------------------ Google
    def _google(self, c, modelo):
        g = c.get("generationConfig") or {}
        t = g.get("thinkingConfig") or {}
        self._sse()
        if t.get("includeThoughts"):
            self._dato({"candidates": [{"content": {"role": "model", "parts": [{"text": "pienso un poco", "thought": True}]}}]})
        eco = f"eco: modelo={modelo} nivel={t.get('thinkingLevel')} presupuesto={t.get('thinkingBudget')} tope={g.get('maxOutputTokens')} turnos={len(c.get('contents', []))}"
        self._dato({"candidates": [{"content": {"role": "model", "parts": [{"text": eco}]}, "finishReason": "STOP"}],
                    "usageMetadata": {"promptTokenCount": 9, "candidatesTokenCount": 20, "thoughtsTokenCount": 5}})


def _texto(x):
    if isinstance(x, str):
        return x
    if isinstance(x, list):
        return "".join(p.get("text", "") for p in x if isinstance(p, dict))
    return ""


def _con_herramienta(sistema, mensajes):
    """«modelo-herramienta»: pide una herramienta (la que diga «usa NOMBRE» o la primera de <tools>) y, cuando le llega
    el resultado, lo cuenta.  Sirve para probar las llamadas a herramientas de «servir» de punta a punta."""
    ultimo = next((_texto(x.get("content")) for x in reversed(mensajes) if x.get("role") == "user"), "")
    if "<tool_response>" in ultimo:
        dentro = ultimo.split("<tool_response>")[-1].split("</tool_response>")[0].strip()
        return "recibido: " + dentro[:120]
    m = re.search(r"usa (\w+)", ultimo)
    nombre = m.group(1) if m else ""
    if not nombre:
        m = re.search(r'"name":\s*"([^"]+)"', sistema)
        nombre = m.group(1) if m else "ninguna"
    args = {"ciudad": "Madrid"}
    if nombre == "ejecutar_codigo":
        args = {"lenguaje": "python", "codigo": "print(6*7)"}
    elif nombre in ("listar_archivos", "leer_archivo"):
        args = {"ruta": ""}
    elif nombre == "delegar":
        args = {"agente": "investigador", "tarea": "usa listar_archivos"}
    elif nombre == "escribir_archivo":
        args = {"ruta": "hola.txt", "contenido": "hola desde el agente"}
    return "Voy a usarla.\n<tool_call>\n" + json.dumps({"name": nombre, "arguments": args}) + "\n</tool_call>"


def _png_falso():
    """Un PNG de 4x4 (para las imágenes por API)."""
    fila = b"\x00" + b"\x20\xa0\x60" * 4
    trozo = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    return (b"\x89PNG\r\n\x1a\n" + trozo(b"IHDR", struct.pack(">IIBBBBB", 4, 4, 8, 2, 0, 0, 0)) + trozo(b"IDAT", zlib.compress(fila * 4)) +
            trozo(b"IEND", b""))


CARPETA_AGENTE = tempfile.mkdtemp(prefix="cece-agente-")  # donde escribe el «modelo-agente»


def _agente(sistema, mensajes):
    """«modelo-agente»: un guion del modo agente (terminal, archivos, captura, ratón, teclado y ventanas).  Al final
    cuenta cuántas imágenes le llegaron y qué le devolvió la última herramienta."""
    hechos = sum(_texto(x.get("content")).count("<tool_response>") for x in mensajes if x.get("role") == "user")
    f = os.path.join(CARPETA_AGENTE, "sub", "agente-prueba.txt")
    pasos = [("terminal", {"orden": "echo hola-agente-42"}),
             ("escribir_archivo", {"ruta": f, "contenido": "hola mundo\nsegunda línea"}),
             ("editar_archivo", {"ruta": f, "buscar": "hola", "reemplazar": "adiós"}),
             ("leer_archivo", {"ruta": f}),
             ("pantalla", {}),
             ("raton", {"accion": "clic", "x": 10, "y": 10}),
             ("teclado", {"texto": "abc", "teclas": "enter"}),
             ("ventanas", {}),
             ("acciones", {"pasos": [{"herramienta": "raton", "accion": "mover", "x": 30, "y": 30},
                                     {"herramienta": "esperar", "segundos": 1},
                                     {"herramienta": "teclado", "teclas": "escape"}]}),
             ("leer_pantalla", {"ocr": False}),
             ("preguntar", {"pregunta": "¿De qué color lo quieres?"})]
    if "PARADO" in "".join(_texto(x.get("content")) for x in mensajes):
        hechos = len(pasos)
    if hechos < len(pasos):
        n, a = pasos[hechos]
        return "Paso %d.\n<tool_call>\n%s\n</tool_call>" % (hechos + 1, json.dumps({"name": n, "arguments": a}, ensure_ascii=False))
    imgs = sum(1 for x in mensajes for p in (x.get("content") if isinstance(x.get("content"), list) else [])
               if isinstance(p, dict) and p.get("type") == "image_url")
    ultimo = next((_texto(x.get("content")) for x in reversed(mensajes) if x.get("role") == "user"), "")
    dentro = ultimo.split("<tool_response>")[-1].split("</tool_response>")[0].strip().replace("\n", " ")
    return f"terminado · herramientas={'pantalla' in sistema and 'terminal' in sistema} · imagenes={imgs} · ultimo={dentro[:60]}"


class IaFalsa:
    def __init__(self):
        self.srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), _Manejador)
        self.url = f"http://127.0.0.1:{self.srv.server_address[1]}"
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()


if __name__ == "__main__":
    ia = IaFalsa()
    print(ia.url, flush=True)
    threading.Event().wait()
