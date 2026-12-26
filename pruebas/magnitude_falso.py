"""🌋 Magnitude falso para las pruebas: se arranca como su motor (magnitude-engine) y contesta como él.

Lee las opciones de la línea de órdenes igual que Magnitude (--model, --port, --served-model, --context-tokens…), apunta
lo que recibió en el archivo de MAGNITUDE_FALSO_REGISTRO (una línea JSON por arranque y por petición) y sirve /health,
/v1/models y /v1/chat/completions en continuo (SSE), con «timings» como Magnitude.  Como él, rechaza (400) que vengan a
la vez reasoning_effort y los interruptores de razonamiento de la plantilla (chat_template_kwargs.enable_thinking…).
Responde con un eco: «magnitude: <último mensaje> · esfuerzo=<reasoning_effort>».
"""
import http.server, json, os, sys, time

REG = os.environ.get("MAGNITUDE_FALSO_REGISTRO", "")


def apuntar(d):
    if REG:
        with open(REG, "a", encoding="utf-8") as f:
            f.write(json.dumps(d, ensure_ascii=False) + "\n")


def opciones(argv):
    o, modelos, i = {}, [], 0
    solas = {"--no-projector", "--fresh-tuning"}
    while i < len(argv):
        a = argv[i]
        if a in solas:
            o[a] = True
            i += 1
            continue
        if not a.startswith("--") or i + 1 >= len(argv):
            print(f"error: unknown argument {a}", file=sys.stderr)
            sys.exit(2)
        if a == "--model":
            modelos.append(argv[i + 1])
        else:
            o[a] = argv[i + 1]
        i += 2
    o["--model"] = modelos
    return o


OPC = opciones(sys.argv[1:])


class M(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def log_message(self, *a):
        pass

    def _json(self, code, d):
        b = json.dumps(d).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        self.wfile.write(b)

    def do_GET(self):
        if self.path == "/health":
            return self._json(200, {"status": "ok"})
        if self.path == "/v1/models":
            return self._json(200, {"object": "list", "data": [{"id": OPC.get("--served-model", "magnitude"), "object": "model"}]})
        self._json(404, {"error": "not found"})

    def do_POST(self):
        n = int(self.headers.get("Content-Length", "0"))
        q = json.loads(self.rfile.read(n) or b"{}")
        apuntar({"peticion": q})
        if self.path != "/v1/chat/completions":
            return self._json(404, {"error": "not found"})
        kw = q.get("chat_template_kwargs") or {}
        crudos = [k for k in ("enable_thinking", "thinking", "thinking_mode", "reasoning_effort", "thinking_budget") if k in kw]
        if q.get("reasoning_effort") is not None and crudos:
            return self._json(400, {"error": {"message": "reasoning_effort conflicts with reasoning controls in chat_template_kwargs"}})
        if q.get("model") != OPC.get("--served-model"):
            return self._json(404, {"error": {"message": f"model {q.get('model')} not served"}})
        ultimo = ""
        for m in q.get("messages", []):
            c = m.get("content")
            if isinstance(c, list):
                c = " ".join(p.get("text", "") for p in c if isinstance(p, dict))
            ultimo = c or ultimo
        texto = f"magnitude: {ultimo[-60:]} · esfuerzo={q.get('reasoning_effort')}"
        if ultimo.startswith("DI «"):  # (lo que se le pide que diga: así llama a una herramienta)
            texto = ultimo[len("DI «"):ultimo.rindex("»")]
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.end_headers()
        trozos = [texto[i:i + 8] for i in range(0, len(texto), 8)]
        for t in trozos:
            ev = {"object": "chat.completion.chunk", "choices": [{"index": 0, "delta": {"content": t}, "finish_reason": None}]}
            self.wfile.write(b"data: " + json.dumps(ev).encode() + b"\n\n")
        fin = {"object": "chat.completion.chunk", "choices": [{"index": 0, "delta": {}, "finish_reason": "stop"}],
               "usage": {"prompt_tokens": 12, "completion_tokens": len(trozos), "total_tokens": 12 + len(trozos)},
               "timings": {"prompt_n": 12, "prompt_ms": 10.0, "prompt_per_second": 1200.0,
                           "predicted_n": len(trozos), "predicted_ms": 20.0, "predicted_per_second": 77.0}}
        self.wfile.write(b"data: " + json.dumps(fin).encode() + b"\n\n")
        self.wfile.write(b"data: [DONE]\n\n")


if __name__ == "__main__":
    apuntar({"arranque": OPC, "nvrtc": os.environ.get("SEISMIC_NVRTC_DIRECTORY", "")})
    if os.environ.get("MAGNITUDE_FALSO_FALLA"):
        print("error: unsupported model architecture (prueba)", file=sys.stderr)
        sys.exit(1)
    host, puerto = OPC.get("--host", "127.0.0.1"), int(OPC.get("--port", "8080"))
    time.sleep(0.3)  # (como un motor que tarda un poco en cargar)
    http.server.ThreadingHTTPServer((host, puerto), M).serve_forever()
