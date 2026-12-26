"""Servidor falso de OpenAI, Anthropic, Google, Kimi y DeepSeek para probar el chat por API sin internet ni gastar.

Responde en continuo (SSE) como cada API y repite lo que le llegó («eco: …»), así la prueba ve qué esfuerzo, thinking o
tope mandó el programa.  Modelos especiales:
  · «…-sin-max»:      rechaza reasoning_effort/effort = max (como un modelo que no lo admite) → el programa baja a xhigh.
  · «…-piensa-mucho»: razona sin parar (más de lo que deja el nivel) → el programa corta y pide la respuesta.
Uso desde probar.py:  ia = IaFalsa(); ia.url → http://127.0.0.1:PUERTO
"""
import tempfile
import base64, http.server, json, os, re, socket, struct, threading, time, zlib

CLAVE = "clave-prueba"
GROQ = ("llama-3.3-70b-versatile", "meta-models/muse-spark-open", "openai/gpt-oss-120b", "openai/gpt-oss-20b", "qwen/qwen3-vieja", "qwen/qwen3.8-27b")


def _revisar_herramientas(c):
    """Tan estricto como las empresas: nombres válidos y cada llamada con su resultado justo detrás.  Devuelve el error, o nada."""
    for t in c.get("tools") or []:
        f = t.get("function") or {}
        if t.get("type") != "function" or not re.fullmatch(r"[A-Za-z0-9_-]{1,64}", f.get("name", "")):
            return f"Invalid 'tools[].function.name': {f.get('name')!r}"
        if len(f.get("description", "")) > 1024 or (f.get("parameters") or {}).get("type") != "object" or not isinstance(f["parameters"].get("properties"), dict):
            return f"Invalid schema for function '{f.get('name')}'"
    if len(c.get("tools") or []) > 128:
        return "Invalid 'tools': array too long"
    faltan = []
    for i, x in enumerate(c.get("messages", [])):
        if x["role"] == "tool":
            if not faltan or x.get("tool_call_id") != faltan.pop(0):
                return f"messages with role 'tool' must be a response to a preceding message with 'tool_calls' ({i})"
            continue
        if faltan:
            return f"An assistant message with 'tool_calls' must be followed by tool messages responding to each 'tool_call_id' ({i})"
        for t in x.get("tool_calls") or []:
            if not re.fullmatch(r"[A-Za-z0-9]{9}", t["id"]) or not isinstance(t["function"]["arguments"], str):
                return "Invalid tool_calls"
            json.loads(t["function"]["arguments"])
            faltan.append(t["id"])
        if "tools" in c and ("<tool_call>" in str(x.get("content")) or "<tool_response>" in str(x.get("content"))):
            return f"(prueba) una llamada quedó en el texto ({i})"
    return "tool_calls without results" if faltan else ""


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


def instrucciones(c):
    """Todo lo que se le dice al modelo antes de la conversación: el sistema y las herramientas, vayan en el texto o aparte."""
    s = next((_texto(x["content"]) for x in c["messages"] if x["role"] == "system"), "")
    for t in c.get("tools") or []:
        f = t["function"]
        s += f"\n- {f['name']}({', '.join(f['parameters'].get('properties', {}))}): {f.get('description', '')}"
    return s


def aplanar(c):
    """La misma petición con las herramientas contadas en el texto: para los modelos de mentira que siguen un guion mirando los mensajes."""
    if "tools" not in c and not any(x["role"] == "tool" for x in c.get("messages", [])):
        return c
    m = []
    for x in c["messages"]:
        x = dict(x)
        if x["role"] == "tool":
            t = f"<tool_response>\n{x['content']}\n</tool_response>"
            if m and m[-1].get("_t"): m[-1]["content"] += "\n" + t
            else: m.append({"role": "user", "content": t, "_t": True})
            continue
        if x.get("tool_calls"):
            x["content"] = (x["content"] or "") + "".join("\n<tool_call>\n" + json.dumps({"name": t["function"]["name"], "arguments": json.loads(t["function"]["arguments"])}, ensure_ascii=False) + "\n</tool_call>" for t in x.pop("tool_calls"))
        if x["role"] == "user" and m and m[-1].get("_t"):  # (lo que venía además en el mensaje de los resultados)
            antes = m.pop()["content"]
            x["content"] = antes + "\n" + x["content"] if isinstance(x["content"], str) else [{"type": "text", "text": antes}] + x["content"]
        m.append(x)
    hs = "".join("\n" + json.dumps({"type": "function", "function": t["function"]}, ensure_ascii=False) for t in c.get("tools") or [])
    if hs:
        if m and m[0]["role"] == "system": m[0]["content"] += "\n<tools>" + hs + "\n</tools>"
        else: m.insert(0, {"role": "system", "content": "<tools>" + hs + "\n</tools>"})
    return {**c, "messages": m}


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

    # ------------------------------------------------------------------ ☁️ varias empresas a la vez (/nube/NOMBRE/…)
    # Cada una con lo suyo: «lenta» deja 8000 tokens por minuto; «llena» siempre está en su límite; «rota» corta la conexión; «cae» la corta
    # solo las dos primeras veces; «mitad» la corta a mitad de la respuesta; «ojos» ve imágenes; «buena» contesta.
    nube = {}

    def _de_nube(self):
        m = re.match(r"/nube/([a-z]+)(/v1)?(/.*)$", self.path)
        return m and (m.group(1), bool(m.group(2)), m.group(3))

    def _cortar(self):
        self.connection.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))  # (de golpe, como un router que se cae)
        self.close_connection = True
        self.connection.close()

    def _nube_modelos(self, quien, v1):
        if quien == "sinv" and not v1:
            return self._json(404, {"error": {"message": "Not found"}})
        if quien == "muda":
            return self._json(404, {"error": {"message": "no models here"}})
        return self._json(200, {"data": [{"id": f"{quien}-grande-120b", "context_length": 131072, "architecture": {"input_modalities": ["text", "image"] if quien == "ojos" else ["text"]}},
                                         {"id": f"{quien}-peque-8b", "context_length": 8192}, {"id": f"{quien}-embed"}]})

    def _nube_chat(self, quien, c):
        N = _Manejador.nube
        N.setdefault(quien, []).append(c)
        veces = len(N[quien])
        if mal := _revisar_herramientas(c):
            return self._json(400, {"error": {"message": mal}})
        if quien == "sinherr" and "tools" in c:  # (un modelo que no admite herramientas aparte)
            return self._json(400, {"error": {"message": "`tool calling` is not supported with this model", "type": "invalid_request_error", "param": "tools"}})
        if quien == "torpe" and "tools" in c and veces in (1, 2):  # (gpt-oss en Groq, a veces)
            return self._json(400, {"error": {"message": "Failed to call a function. Please adjust your prompt. See 'failed_generation' for more details.", "type": "invalid_request_error", "code": "tool_use_failed"}})
        letras = sum(len(x["content"]) if isinstance(x["content"], str) else sum(len(p.get("text") or "") for p in x["content"]) for x in c["messages"]) + len(json.dumps(c.get("tools") or ""))
        tokens = letras // 4 + (c.get("max_tokens") or 0)
        if quien == "rota" or (quien == "cae" and veces <= 2):
            return self._cortar()
        if quien == "llena":
            b = json.dumps({"error": {"message": f"Rate limit reached for model `{c['model']}` on tokens per minute (TPM): Limit 6000, Used 5990, Requested 900. Please try again in 41.2s."}}).encode()
            self.send_response(429); self.send_header("Retry-After", "41"); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
            return
        if quien == "lenta" and tokens > 8000:
            return self._json(413, {"error": {"message": f"Request too large for model `{c['model']}` in organization `org_1` service tier `on_demand` on tokens per minute (TPM): Limit 8000, Requested {tokens}, please reduce your message size and try again.", "type": "tokens", "code": "rate_limit_exceeded"}})
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        for k, v in (("x-ratelimit-limit-tokens", "8000"), ("x-ratelimit-remaining-tokens", "7000"), ("x-ratelimit-reset-tokens", "7.5s"), ("x-ratelimit-limit-requests", "30")) if quien == "lenta" else ():
            self.send_header(k, v)
        self.end_headers()
        imgs = sum(p.get("type") == "image_url" for x in c["messages"] if isinstance(x["content"], list) for p in x["content"])
        ultimo = _texto(c["messages"][-1]["content"])
        if quien == "mitad" and "Continue" not in ultimo and "continue" not in ultimo:
            self._dato({"choices": [{"index": 0, "delta": {"content": "Primera mitad de la respuesta, que se queda a medias "}}]})
            time.sleep(0.3)
            return self._cortar()
        eco = "una foto de un gato" if imgs and "Describe this image" in ultimo else f"eco: {quien} modelo={c['model']} mensajes={len(c['messages'])} tokens={tokens} imagenes={imgs} gato={'gato' in ultimo}"
        if quien == "mitad": eco = "se queda a medias y aquí acaba."
        guion = _Manejador.guiones.get(quien)
        if callable(guion):  # (contesta según lo que le llega: para varias a la vez)
            eco = guion(c)
        elif guion:  # (lo que contesta cada vez, por orden)
            eco = guion.pop(0)
            if callable(eco): eco = eco(ultimo)
        if isinstance(eco, tuple): time.sleep(eco[0]); eco = eco[1]
        if "tools" in c:
            eco = self._llamar_aparte(eco)
        if eco: self._dato({"choices": [{"index": 0, "delta": {"content": eco}}]})
        self._dato({"choices": [{"index": 0, "delta": {}, "finish_reason": "stop"}], "usage": {"prompt_tokens": letras // 4, "completion_tokens": 30}})
        self.wfile.write(b"data: [DONE]\n\n")

    guiones = {}

    def _llamar_aparte(self, eco):
        """Con «tools» en la petición, las llamadas van como las manda una empresa de verdad: aparte y con los argumentos a trozos."""
        n = 0
        for m in re.finditer(r"<tool_call>\s*(.*?)\s*</tool_call>", eco, re.S):
            j = json.loads(m.group(1)); a = json.dumps(j["arguments"], ensure_ascii=False); k = len(a) // 2
            self._dato({"choices": [{"index": 0, "delta": {"tool_calls": [{"index": n, "id": f"call_{n}x", "type": "function", "function": {"name": j["name"], "arguments": ""}}]}}]})
            for t in (a[:k], a[k:]):
                self._dato({"choices": [{"index": 0, "delta": {"tool_calls": [{"index": n, "function": {"arguments": t}}]}}]})
            n += 1
        return re.sub(r"<tool_call>.*?</tool_call>", "", eco, flags=re.S).strip()

    def do_GET(self):
        if n := self._de_nube():
            if n[0] == "abierta" or self._clave_ok():
                return self._nube_modelos(n[0], n[1])
        if not self._clave_ok():
            return self._json(401, {"error": {"message": "Incorrect API key provided"}})
        if self.path.startswith("/groq/models"):  # (como la de verdad: también voz, filtros y retirados)
            return self._json(200, {"object": "list", "data": [{"id": x, "object": "model", "active": x != "retirado-1b", "context_window": 131072} for x in
                (*GROQ, "whisper-large-v3", "canopylabs/orpheus-v1-english", "meta-llama/llama-prompt-guard-2-22m", "retirado-1b")]})
        if self.path.startswith("/models") or self.path.startswith("/v1/models"):
            if "pageSize" in self.path:
                return self._json(200, {"models": [{"name": "models/gemini-3.1-pro-preview"}, {"name": "models/gemini-2.5-flash"}]})
            return self._json(200, {"data": [{"id": "modelo-a"}, {"id": "modelo-b"}]})
        self._json(404, {"error": {"message": "no existe"}})

    def do_POST(self):
        n = int(self.headers.get("Content-Length") or 0)
        cuerpo = json.loads(self.rfile.read(n) or b"{}")
        if (d := self._de_nube()) and (d[0] == "abierta" or self._clave_ok()):
            try:
                return self._nube_chat(d[0], cuerpo)
            except (BrokenPipeError, ConnectionResetError, ValueError):
                return
        if not self._clave_ok():
            return self._json(401, {"error": {"message": "invalid x-api-key", "type": "authentication_error"}})
        try:
            if self.path == "/groq/chat/completions":
                self._groq(cuerpo)
            elif self.path.endswith("/chat/completions"):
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

    # ------------------------------------------------------------------ Groq (tan estricto como el de verdad)
    def _groq(self, c):
        m, msgs = c.get("model", ""), c.get("messages", [])
        esf, fmt, tope = c.get("reasoning_effort"), c.get("reasoning_format"), c.get("max_completion_tokens")
        mal = lambda t, codigo=400: self._json(codigo, {"error": {"message": t, "type": "invalid_request_error"}})
        if m.split("-prueba")[0] not in GROQ:
            return mal(f"The model `{m}` does not exist or you do not have access to it.", 404)
        for i, x in enumerate(msgs):
            for k in x:
                if k not in ("role", "content", "tool_calls", "tool_call_id"):
                    return mal(f"'messages.{i}' : for 'role:{x['role']}' the following must be satisfied[('messages.{i}' : property '{k}' is unsupported)]")
        vale = next((v for k, v in (("gpt-oss", ("low", "medium", "high")), ("qwen3.8", ("none", "default", "low", "medium", "high")),
                                    ("qwen3-vieja", ("none", "default")), ("muse", ("low", "medium", "high", "xhigh"))) if k in m), ())
        if esf and not vale:
            return mal("`reasoning_effort` is not supported with this model")
        if esf and esf not in vale:
            return mal(f"`reasoning_effort` must be one of {', '.join(vale)}")
        if fmt and "qwen" not in m and "muse" not in m:
            return mal("`reasoning_format` is not supported with this model")
        if "max_tokens" in c:
            return mal("max_tokens is deprecated")
        imgs = sum(p.get("type") == "image_url" for x in msgs if isinstance(x.get("content"), list) for p in x["content"])
        if imgs > 3:
            return mal("Too many images provided. This model supports up to 3 images")
        lleno = lambda pedido, resto, codigo: mal(f"R{resto[0]} for model `{m}` in organization `org_1` service tier `on_demand` on tokens per minute (TPM): Limit 8000, {resto[1]}Requested {pedido}, {resto[2]}", codigo)
        if "-prueba-minuto" in m and 1500 + (tope or 65536) > 8000:
            return lleno(1500 + (tope or 65536), ("equest too large", "", "please reduce your message size and try again."), 413)
        if "-prueba-enorme" in m:
            return lleno(52000, ("equest too large", "", "please reduce your message size and try again."), 413)
        if "-prueba-espera" in m:
            _Manejador.esperas = getattr(_Manejador, "esperas", 0) + 1
            if _Manejador.esperas % 2:
                return lleno(1200, ("ate limit reached", "Used 7900, ", "Please try again in 1.5s. Need more tokens?"), 429)
        self._sse()
        piensa = "gpt-oss" in m or "muse" in m or (esf not in (None, "none", "default"))
        if piensa:
            self._dato({"choices": [{"index": 0, "delta": {"reasoning": "pienso. ", "content": ""}}]})
        eco = f"eco: groq modelo={m} esfuerzo={esf} formato={fmt} tope={tope} turnos={sum(x['role'] == 'user' for x in msgs)} imagenes={imgs}"
        self._dato({"choices": [{"index": 0, "delta": {"content": eco}}]})
        self._dato({"choices": [{"index": 0, "delta": {}, "finish_reason": "stop"}], "x_groq": {"id": "req_1", "usage": {"prompt_tokens": 41, "completion_tokens": 17}}})
        self.wfile.write(b"data: [DONE]\n\n")

    # ------------------------------------------------------------------ OpenAI, Kimi y DeepSeek
    def _openai(self, c):
        m = c.get("model", "")
        if mal := _revisar_herramientas(c):
            return self._json(400, {"error": {"message": mal}})
        aparte = "tools" in c
        c = aplanar(c)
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
        if aparte: eco = self._llamar_aparte(eco)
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
        if c.get("tools"):  # (una llamada aparte, firmada: quiere la firma de vuelta y el resultado con su nombre)
            fs = c["tools"][0]["functionDeclarations"]
            partes = [p for x in c["contents"] for p in x["parts"]]
            hecha = next((p for p in partes if "functionCall" in p), None)
            r = next((p["functionResponse"] for p in partes if "functionResponse" in p), None)
            if hecha is None and "usa leer_archivo" in _texto(c["contents"][-1]["parts"]) and any(f["name"] == "leer_archivo" and f["parametersJsonSchema"]["properties"] for f in fs):
                self._dato({"candidates": [{"content": {"role": "model", "parts": [{"text": "Voy. "}, {"functionCall": {"name": "leer_archivo", "args": {"ruta": "uno.txt"}}, "thoughtSignature": "FIRMA-1"}]}, "finishReason": "STOP"}]})
                return
            if hecha is not None:
                self._dato({"candidates": [{"content": {"role": "model", "parts": [{"text": f"firma {hecha.get('thoughtSignature')} {r and r['name']}={r and r['response']['result']}"}]}, "finishReason": "STOP"}]})
                return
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
