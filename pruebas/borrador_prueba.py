"""⚡ Hace un borrador DFlash-2 diminuto (con pesos al azar) para un modelo de prueba: no acierta nada, pero tiene la forma de
los de verdad, así que ik_llama.cpp lo carga y lo usa.  Sin dependencias.

    python3 borrador_prueba.py MODELO.gguf BORRADOR.gguf
"""
import random, struct, sys

TAM = {0: 1, 1: 1, 2: 2, 3: 2, 4: 4, 5: 4, 6: 4, 7: 1, 10: 8, 11: 8, 12: 8}


def leer_kv(ruta):
    """{clave: (bytes tal cual, valor si es un entero)} de la cabecera de un GGUF."""
    with open(ruta, "rb") as f:
        assert f.read(4) == b"GGUF"
        _, _, n = struct.unpack("<IQQ", f.read(20))
        r = {}
        for _ in range(n):
            clave = f.read(struct.unpack("<Q", f.read(8))[0]).decode()
            ini = f.tell()
            tipo = struct.unpack("<I", f.read(4))[0]
            valor = None

            def saltar(t):
                if t == 8: f.seek(struct.unpack("<Q", f.read(8))[0], 1)
                elif t == 9:
                    s, k = struct.unpack("<IQ", f.read(12))
                    if s in (8, 9):
                        for _ in range(k): saltar(s)
                    else: f.seek(TAM[s] * k, 1)
                else: f.seek(TAM[t], 1)

            if tipo in (4, 5):
                valor = struct.unpack("<I", f.read(4))[0]
            else: saltar(tipo)
            fin = f.tell()
            f.seek(ini)
            r[clave] = (f.read(fin - ini), valor)
        return r


def hacer(modelo, salida, ancho=None, capas=(1, 2, 3), toma=None, vocabulario=True):
    kv = leer_kv(modelo)
    arch = kv["general.architecture"][0][12:].decode()
    n = ancho or kv[arch + ".embedding_length"][1]
    vocab = struct.unpack("<Q", kv["tokenizer.ggml.tokens"][0][8:16])[0]
    bloque, nucleo, grupo, rango, k, cab, ff = 8, 3, 8, 4, 4, 4, 2 * n
    u32 = lambda v: struct.pack("<II", 4, v)
    f32 = lambda v: struct.pack("<If", 6, v)
    txt = lambda s: struct.pack("<IQ", 8, len(s.encode())) + s.encode()
    meta = {"general.architecture": txt("dflash"), "general.name": txt("Borrador de prueba"), "dflash.block_count": u32(1), "dflash.context_length": u32(4096),
            "dflash.embedding_length": u32(n), "dflash.feed_forward_length": u32(ff), "dflash.attention.head_count": u32(cab),
            "dflash.attention.head_count_kv": u32(cab), "dflash.attention.key_length": u32(n // cab), "dflash.attention.value_length": u32(n // cab),
            "dflash.attention.layer_norm_rms_epsilon": f32(1e-6), "dflash.rope.freq_base": f32(1e6), "dflash.rope.dimension_count": u32(n // cab),
            "dflash.block_size": u32(bloque), "dflash.conv_kernel_size": u32(nucleo), "dflash.conv_group_size": u32(grupo),
            "dflash.selector_rank": u32(rango), "dflash.selector_top_k": u32(k), "dflash.vocab_size": u32(vocab),
            "dflash.target_layers": struct.pack("<IIQ", 9, 4, len(capas)) + struct.pack(f"<{len(capas)}I", *capas),
            "dflash.attention.causal": struct.pack("<IB", 7, 0), "general.alignment": u32(32)}
    if toma: meta["dflash.target_tap"] = txt(toma)
    for c, (b, _) in kv.items():
        if vocabulario and c.startswith("tokenizer.") and c != "tokenizer.chat_template": meta[c] = b
    meta["tokenizer.ggml.mask_token_id"] = u32(vocab - 1)
    conv = 2 * nucleo * (n // grupo)
    t = {"fc.weight": (n * len(capas), n), "enc.output_norm.weight": (n,), "output_norm.weight": (n,), "selector_predecessor.weight": (rango, vocab),
         "selector_successor.weight": (rango, vocab), "selector_hidden.weight": (n, rango), "blk.0.attn_norm.weight": (n,), "blk.0.attn_q.weight": (n, n),
         "blk.0.attn_k.weight": (n, n), "blk.0.attn_v.weight": (n, n), "blk.0.attn_output.weight": (n, n), "blk.0.attn_q_norm.weight": (n // cab,),
         "blk.0.attn_k_norm.weight": (n // cab,), "blk.0.ffn_norm.weight": (n,), "blk.0.ffn_gate.weight": (n, ff), "blk.0.ffn_down.weight": (ff, n),
         "blk.0.ffn_up.weight": (n, ff), "blk.0.attn_conv_base": (n, nucleo, 2), "blk.0.attn_conv_proj.weight": (n, conv),
         "blk.0.ffn_conv_base": (n, nucleo, 2), "blk.0.ffn_conv_proj.weight": (n, conv)}
    az = random.Random(7)
    azar = b"".join(struct.pack("<f", az.gauss(0, 0.05)) for _ in range(4096))
    sitio, infos, datos = 0, b"", []
    for nombre, ne in t.items():
        total = 4
        for x in ne: total *= x
        infos += struct.pack("<Q", len(nombre)) + nombre.encode() + struct.pack("<I", len(ne)) + struct.pack(f"<{len(ne)}Q", *ne) + struct.pack("<IQ", 0, sitio)
        b = struct.pack("<f", 1.0) * (total // 4) if "norm" in nombre else (azar * (total // len(azar) + 1))[:total]
        b += b"\0" * (-total % 32)
        datos.append(b)
        sitio += len(b)
    cabecera = b"GGUF" + struct.pack("<IQQ", 3, len(t), len(meta))
    for c, b in meta.items(): cabecera += struct.pack("<Q", len(c.encode())) + c.encode() + b
    cabecera += infos
    with open(salida, "wb") as f:
        f.write(cabecera + b"\0" * (-len(cabecera) % 32) + b"".join(datos))


if __name__ == "__main__":
    hacer(sys.argv[1], sys.argv[2])
