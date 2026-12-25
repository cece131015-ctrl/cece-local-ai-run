#!/usr/bin/env python3
"""🎤 Un «Qwen3-ASR» de juguete (medio mega), con la misma forma que el de verdad: oiga lo que oiga, dice siempre lo mismo.
Sirve para probar todo el camino de la voz sin bajar el modelo: el sonido, su plantilla, cómo se le pide y cómo se le entiende."""
import array, pathlib, random, struct, sys

PLANTILLA = r"""{%- for message in messages -%}
{{- '<|im_start|>' + message.role + '\n' -}}
{%- if message.role == 'assistant' and message.reasoning_content is defined and message.reasoning_content -%}
{{- message.reasoning_content + '<asr_text>' -}}
{%- endif -%}
{{- message.content + '<|im_end|>\n' -}}
{%- endfor -%}
{%- if add_generation_prompt -%}{{- '<|im_start|>assistant\n' -}}{%- endif -%}
"""


def cadena(s):
    b = s.encode()
    return struct.pack("<Q", len(b)) + b


def valor(v):
    if isinstance(v, bool): return struct.pack("<I?", 7, v)
    if isinstance(v, int): return struct.pack("<II", 4, v)
    if isinstance(v, float): return struct.pack("<If", 6, v)
    if isinstance(v, str): return struct.pack("<I", 8) + cadena(v)
    if isinstance(v[0], str): return struct.pack("<IIQ", 9, 8, len(v)) + b"".join(map(cadena, v))
    if isinstance(v[0], float): return struct.pack("<IIQ", 9, 6, len(v)) + struct.pack(f"<{len(v)}f", *v)
    return struct.pack("<IIQ", 9, 5, len(v)) + struct.pack(f"<{len(v)}i", *v)


def escribir(f, meta, tensores):
    """tensores: {nombre: (dimensiones de GGUF, lista de floats)}"""
    cab = b"GGUF" + struct.pack("<IQQ", 3, len(tensores), len(meta)) + b"".join(cadena(k) + valor(v) for k, v in meta.items())
    datos = bytearray()
    for n, (dims, x) in tensores.items():
        total = 1
        for d in dims: total *= d
        assert total == len(x), (n, dims, len(x))
        datos += b"\0" * (-len(datos) % 32)
        cab += cadena(n) + struct.pack("<I", len(dims)) + struct.pack(f"<{len(dims)}Q", *dims) + struct.pack("<IQ", 0, len(datos))
        datos += array.array("f", x).tobytes()
    pathlib.Path(f).write_bytes(cab + b"\0" * (-len(cab) % 32) + bytes(datos))


def hacer(carpeta, dice=("language", "ĠSpanish", "<asr_text>", "¡Hola", "ĠCece", "!")):
    carpeta = pathlib.Path(carpeta)
    carpeta.mkdir(parents=True, exist_ok=True)
    r = random.Random(7)
    ruido = lambda n, a=0.05: [r.uniform(-a, a) for _ in range(n)]
    # El texto: cada byte, una ficha, y las palabras que dice.
    letra = {}
    visibles = [*range(33, 127), *range(161, 173), *range(174, 256)]
    k = 0
    for b in range(256):
        if b in visibles: letra[b] = chr(b)
        else: letra[b] = chr(256 + k); k += 1
    en_letras = lambda s: s if s.startswith("<") else "".join(letra[b] for b in s.replace("Ġ", " ").encode())
    dice = [en_letras(x) for x in dice]
    especiales = ["<|im_start|>", "<|im_end|>", "<|audio_start|>", "<|audio_pad|>", "<|audio_end|>", "<asr_text>"]
    fichas = [letra[b] for b in range(256)] + especiales
    fichas += [x for x in dice if x not in fichas]
    tipos = [1] * 256 + [3] * 5 + [4] + [1] * (len(fichas) - 262)
    ancho, V = 64, len(fichas)
    emb = [[r.choice((-1.0, 1.0)) for _ in range(ancho)] for _ in range(V)]
    # Lo que viene detrás de cada ficha: el salto de línea de «assistant», lo que dice, y el final.
    sigue = [[0.0] * ancho for _ in range(V)]
    camino = [fichas.index(letra[10])] + [fichas.index(x) for x in dice] + [fichas.index("<|im_end|>")]
    for a, b in zip(camino, camino[1:]): sigue[b] = [x + y for x, y in zip(sigue[b], emb[a])]
    a = "qwen3vl."
    ceros = lambda n: [0.0] * n
    escribir(carpeta / "Qwen3-ASR-0.6B-Q8_0.gguf", {
        "general.architecture": "qwen3vl", "general.name": "voz de prueba", a + "block_count": 1, a + "context_length": 4096, a + "embedding_length": ancho,
        a + "feed_forward_length": 32, a + "attention.head_count": 2, a + "attention.head_count_kv": 2, a + "attention.key_length": 32, a + "attention.value_length": 32,
        a + "attention.layer_norm_rms_epsilon": 1e-6, a + "rope.freq_base": 10000.0, a + "rope.dimension_sections": [6, 5, 5, 0], a + "n_deepstack_layers": 0,
        "tokenizer.ggml.model": "gpt2", "tokenizer.ggml.pre": "qwen2", "tokenizer.ggml.tokens": fichas, "tokenizer.ggml.token_type": tipos,
        "tokenizer.ggml.merges": [letra[122] + " " + letra[122]], "tokenizer.ggml.eos_token_id": 257, "tokenizer.ggml.bos_token_id": 257, "tokenizer.ggml.add_bos_token": False,
        "tokenizer.chat_template": PLANTILLA,
    }, {
        "token_embd.weight": ((ancho, V), [x for e in emb for x in e]), "output_norm.weight": ((ancho,), [1.0] * ancho), "output.weight": ((ancho, V), [x for e in sigue for x in e]),
        "blk.0.attn_norm.weight": ((ancho,), [1.0] * ancho), "blk.0.ffn_norm.weight": ((ancho,), [1.0] * ancho),
        "blk.0.attn_q.weight": ((ancho, 64), ruido(ancho * 64)), "blk.0.attn_k.weight": ((ancho, 64), ruido(ancho * 64)), "blk.0.attn_v.weight": ((ancho, 64), ruido(ancho * 64)),
        "blk.0.attn_output.weight": ((64, ancho), ceros(ancho * 64)), "blk.0.attn_q_norm.weight": ((32,), [1.0] * 32), "blk.0.attn_k_norm.weight": ((32,), [1.0] * 32),
        "blk.0.ffn_gate.weight": ((ancho, 32), ruido(ancho * 32)), "blk.0.ffn_up.weight": ((ancho, 32), ruido(ancho * 32)), "blk.0.ffn_down.weight": ((32, ancho), ceros(ancho * 32)),
    })
    # El oído: 3 convoluciones, una capa y el paso al ancho del texto.
    c, d = 4, 16
    t = {"a.position_embd.weight": ((d, 1500), ruido(d * 1500)), "a.conv_out.weight": ((16 * c, d), ruido(16 * c * d)), "a.post_ln.weight": ((d,), [1.0] * d), "a.post_ln.bias": ((d,), ceros(d)),
         "mm.a.mlp.1.weight": ((d, d), ruido(d * d)), "mm.a.mlp.1.bias": ((d,), ceros(d)), "mm.a.mlp.2.weight": ((d, ancho), ruido(d * ancho)), "mm.a.mlp.2.bias": ((ancho,), ceros(ancho))}
    for i, de in ((1, 1), (2, c), (3, c)):
        t[f"a.conv2d.{i}.weight"] = ((3, 3, de, c), ruido(9 * de * c, 0.3))
        t[f"a.conv2d.{i}.bias"] = ((1, 1, c), ceros(c))
    for n in ("attn_q", "attn_k", "attn_v", "attn_out"):
        t[f"a.blk.0.{n}.weight"], t[f"a.blk.0.{n}.bias"] = ((d, d), ruido(d * d)), ((d,), ceros(d))
    for n in ("ln1", "ln2"): t[f"a.blk.0.{n}.weight"], t[f"a.blk.0.{n}.bias"] = ((d,), [1.0] * d), ((d,), ceros(d))
    t["a.blk.0.ffn_up.weight"], t["a.blk.0.ffn_up.bias"] = ((d, 32), ruido(d * 32)), ((32,), ceros(32))
    t["a.blk.0.ffn_down.weight"], t["a.blk.0.ffn_down.bias"] = ((32, d), ruido(d * 32)), ((d,), ceros(d))
    escribir(carpeta / "mmproj-Qwen3-ASR-0.6B-Q8_0.gguf", {
        "general.architecture": "clip", "general.type": "mmproj", "clip.has_audio_encoder": True, "clip.projector_type": "qwen3a", "clip.audio.embedding_length": d,
        "clip.audio.feed_forward_length": 32, "clip.audio.block_count": 1, "clip.audio.projection_dim": ancho, "clip.audio.attention.head_count": 2,
        "clip.audio.attention.layer_norm_epsilon": 1e-5, "clip.audio.num_mel_bins": 128, "clip.use_gelu": True,
    }, t)


def hacer_habla(carpeta):
    """🔊 Un «Kokoro» de juguete: no dice nada (hace un ruido), pero con la forma del de verdad: sus fichas son los sonidos, sus voces y sus
    tres pasos (duración, tono y onda).  Cada sonido dura siempre lo mismo: 2 cuadros de 25 ms."""
    carpeta = pathlib.Path(carpeta)
    carpeta.mkdir(parents=True, exist_ok=True)
    r = random.Random(11)
    ruido = lambda n, a=0.05: [r.uniform(-a, a) for _ in range(n)]
    ceros, unos = lambda n: [0.0] * n, lambda n: [1.0] * n
    # (el vocabulario de Kokoro: los signos, las letras y los símbolos del alfabeto fonético)
    signos = list(";:,.!?—…\"()“” ") + [chr(c) for c in range(65, 91)] + [chr(c) for c in range(97, 123)] + list("ɑɐɒæβɔɕçɖðʤəɘɚɛɜɟɡɥɨɪʝɯɰŋɳɲɴøɸθœɹɾɻʁɽʂʃʈʧʉʊʋʌɣɤχʎʒʔˈˌːʰʲ")
    fichas = ["<pad>"] + signos
    V, n, tok = len(fichas), 16, 8
    capa = {}
    for x in ("attn_q", "attn_k", "attn_v", "attn_output"): capa[f"blk.0.{x}.weight"], capa[f"blk.0.{x}.bias"] = ((n, n), ruido(n * n)), ((n,), ceros(n))
    for x in ("attn_output_norm", "layer_output_norm"): capa[f"blk.0.{x}.weight"], capa[f"blk.0.{x}.bias"] = ((n,), unos(n)), ((n,), ceros(n))
    capa.update({"blk.0.ffn_up.weight": ((n, 32), ruido(n * 32)), "blk.0.ffn_up.bias": ((32,), ceros(32)), "blk.0.ffn_down.weight": ((32, n), ruido(n * 32)), "blk.0.ffn_down.bias": ((n,), ceros(n))})
    escribir(carpeta / "Kokoro-82M-F32.gguf", {
        "general.architecture": "kokoro", "general.name": "voz de prueba", "kokoro.block_count": 2, "kokoro.context_length": 512, "kokoro.embedding_length": n, "kokoro.feed_forward_length": 32,
        "kokoro.attention.head_count": 2, "kokoro.attention.layer_norm_epsilon": 1e-12, "kokoro.attention.causal": False, "kokoro.pooling_type": 0,
        "tokenizer.ggml.model": "llama", "tokenizer.ggml.pre": "default", "tokenizer.ggml.tokens": fichas, "tokenizer.ggml.scores": [0.0] * V, "tokenizer.ggml.token_type": [3] + [1] * (V - 1),
        "tokenizer.ggml.bos_token_id": 0, "tokenizer.ggml.eos_token_id": 0, "tokenizer.ggml.padding_token_id": 0, "tokenizer.ggml.add_bos_token": False, "tokenizer.ggml.add_eos_token": False,
    }, {"token_embd.weight": ((n, V), ruido(n * V)), "position_embd.weight": ((tok, 512), ruido(tok * 512)), "token_embd_norm.weight": ((tok,), unos(tok)), "token_embd_norm.bias": ((tok,), ceros(tok)),
        "token_embd_proj.weight": ((tok, n), ruido(tok * n)), "token_embd_proj.bias": ((n,), ceros(n)), **capa})
    H, E = 512, 128
    t = {}
    def conv(nombre, k, de, a, sesgo=0.0): t[nombre + ".weight"], t[nombre + ".bias"] = ((k, de, a), ruido(k * de * a)), ((a,), [sesgo] * a)
    def lineal(nombre, de, a): t[nombre + ".weight"], t[nombre + ".bias"] = ((de, a), ceros(de * a)), ((a,), ceros(a))
    def lstm(nombre, de):
        for x in ("", "_reverse"):
            t[f"{nombre}.weight_ih_l0{x}"], t[f"{nombre}.weight_hh_l0{x}"], t[f"{nombre}.bias_l0{x}"] = ((de, 2 * H), ceros(de * 2 * H)), ((H // 2, 2 * H), ceros(H * H)), ((2 * H,), unos(2 * H))
    def bloque(nombre, de, a, sube=False):
        lineal(nombre + ".norm1.fc", E, 2 * de); lineal(nombre + ".norm2.fc", E, 2 * a)
        conv(nombre + ".conv1", 3, de, a); conv(nombre + ".conv2", 3, a, a)
        if de != a: conv(nombre + ".conv1x1", 1, de, a)
        if sube: t[nombre + ".pool.weight"], t[nombre + ".pool.bias"] = ((de, 3), [0.5] * (3 * de)), ((de,), ceros(de))
    def rama(nombre, c):
        for j in range(3):
            for m in "12":
                conv(f"{nombre}.convs{m}.{j}", 3, c, c); lineal(f"{nombre}.adain{m}.{j}.fc", E, 2 * c); t[f"{nombre}.alpha{m}.{j}"] = ((c,), unos(c))
    p, d = "a.gen.pred.", "a.gen.dec."
    lineal("a.gen.bert_enc", n, H)
    lstm(p + "text_encoder.lstms.0", H + E); lineal(p + "text_encoder.lstms.1.fc", E, 2 * H); lstm(p + "lstm", H + E); lstm(p + "shared", H + E)
    t[p + "duration_proj.linear_layer.weight"], t[p + "duration_proj.linear_layer.bias"] = ((H, 4), ceros(H * 4)), ((4,), [6.0, 6.0, -9.0, -9.0])
    for c in ("F0", "N"):
        bloque(p + c + ".0", H, 8); bloque(p + c + ".1", 8, 8, True); bloque(p + c + ".2", 8, 8)
        conv(p + c + "_proj", 1, 8, 1, 150.0 if c == "F0" else 1.0)
    t["a.gen.text.embedding.weight"] = ((H, V), ruido(H * V))
    conv("a.gen.text.cnn.0.0", 1, H, H)
    t["a.gen.text.cnn.0.1.gamma"], t["a.gen.text.cnn.0.1.beta"] = ((H,), unos(H)), ((H,), ceros(H))
    lstm("a.gen.text.lstm", H)
    conv(d + "F0_conv", 3, 1, 1); conv(d + "N_conv", 3, 1, 1); conv(d + "asr_res.0", 1, H, 4)
    bloque(d + "encode", H + 2, 8); bloque(d + "decode.0", 8 + 4 + 2, 8, True)
    g = d + "generator."
    conv(g + "ups.0", 20, 4, 8); conv(g + "ups.1", 12, 2, 4)
    t[g + "ups.0.bias"], t[g + "ups.1.bias"] = ((4,), ceros(4)), ((2,), ceros(2))
    conv(g + "noise_convs.0", 12, 22, 4); conv(g + "noise_convs.1", 1, 22, 2)
    rama(g + "noise_res.0", 4); rama(g + "noise_res.1", 2)
    for i in range(6): rama(f"{g}resblocks.{i}", 4 if i < 3 else 2)
    conv(g + "conv_post", 7, 2, 22, -1.5)
    t[g + "m_source.l_linear.weight"], t[g + "m_source.l_linear.bias"] = ((9,), unos(9)), ((1,), ceros(1))
    for v in ("af_heart", "am_michael", "ef_dora", "em_alex"): t["voice." + v] = ((2 * E, 4), ruido(8 * E))
    escribir(carpeta / "mmproj-Kokoro-82M-F16.gguf", {
        "general.architecture": "clip", "general.type": "mmproj", "clip.has_gen_audio_encoder": True, "clip.gen.audio.projector_type": "kokoro", "clip.gen.audio.projection_dim": n,
        "clip.gen.audio.embedding_length": H, "clip.gen.audio.feed_forward_length": H, "clip.gen.audio.block_count": 3, "clip.gen.audio.attention.head_count": 1,
        "clip.gen.audio.attention.layer_norm_epsilon": 1e-5, "clip.gen.audio.default_voice": "af_heart",
    }, t)


def sonido(f, seg=1.5, volumen=6000, hz=16000):
    """Un WAV: un tono que sube y baja (o silencio, con volumen 0)."""
    import math, wave
    with wave.open(str(f), "wb") as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(hz)
        w.writeframes(array.array("h", [int(volumen * math.sin(i * 0.05) * abs(math.sin(i / hz * 6))) for i in range(int(seg * hz))]).tobytes())


if __name__ == "__main__":
    hacer(sys.argv[1])
    hacer_habla(sys.argv[1])
