#!/usr/bin/env python3
"""Crea un proyector de imágenes (mmproj) diminuto con pesos al azar, tipo LLaVA (CLIP + MLP), para probar la visión del
modo agente sin descargar un modelo de verdad.  Las imágenes se convierten en `n_parches` «tokens» del tamaño del
modelo de texto que se le diga (--n-embd).

    python scripts/crear_mmproj_prueba.py salida.gguf --n-embd 64

Necesita gguf-py (pip install gguf, o el de llama.cpp en PYTHONPATH) y numpy.
"""
import argparse

import numpy as np
import gguf


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("salida")
    ap.add_argument("--n-embd", type=int, default=64, help="tamaño de los embeddings del modelo de texto")
    ap.add_argument("--imagen", type=int, default=32, help="lado de la imagen que ve (píxeles)")
    ap.add_argument("--parche", type=int, default=8)
    a = ap.parse_args()

    rng = np.random.default_rng(42)
    d, ff, capas, cabezas = 32, 64, 2, 2
    n_parches = (a.imagen // a.parche) ** 2

    def t(*forma, esc=0.05):
        return (rng.standard_normal(forma) * esc).astype(np.float32)

    w = gguf.GGUFWriter(a.salida, "clip")
    w.add_string("general.name", "mmproj de prueba")
    w.add_string("clip.projector_type", "mlp")
    w.add_bool("clip.has_vision_encoder", True)
    w.add_bool("clip.use_gelu", True)
    w.add_uint32("clip.vision.image_size", a.imagen)
    w.add_uint32("clip.vision.patch_size", a.parche)
    w.add_uint32("clip.vision.embedding_length", d)
    w.add_uint32("clip.vision.feed_forward_length", ff)
    w.add_uint32("clip.vision.block_count", capas)
    w.add_uint32("clip.vision.projection_dim", a.n_embd)
    w.add_uint32("clip.vision.attention.head_count", cabezas)
    w.add_float32("clip.vision.attention.layer_norm_epsilon", 1e-5)
    w.add_array("clip.vision.image_mean", [0.5, 0.5, 0.5])
    w.add_array("clip.vision.image_std", [0.5, 0.5, 0.5])
    w.add_uint32("general.file_type", 0)

    # (en numpy las dimensiones van al revés que en ggml)
    w.add_tensor("v.patch_embd.weight", t(d, 3, a.parche, a.parche))
    w.add_tensor("v.position_embd.weight", t(n_parches, d))
    w.add_tensor("v.pre_ln.weight", np.ones(d, np.float32))
    w.add_tensor("v.pre_ln.bias", np.zeros(d, np.float32))
    for i in range(capas):
        p = f"v.blk.{i}."
        for n in ("attn_q", "attn_k", "attn_v", "attn_out"):
            w.add_tensor(p + n + ".weight", t(d, d))
            w.add_tensor(p + n + ".bias", t(d))
        for n in ("ln1", "ln2"):
            w.add_tensor(p + n + ".weight", np.ones(d, np.float32))
            w.add_tensor(p + n + ".bias", np.zeros(d, np.float32))
        w.add_tensor(p + "ffn_up.weight", t(ff, d))
        w.add_tensor(p + "ffn_up.bias", t(ff))
        w.add_tensor(p + "ffn_down.weight", t(d, ff))
        w.add_tensor(p + "ffn_down.bias", t(d))
    w.add_tensor("mm.0.weight", t(a.n_embd, d))
    w.add_tensor("mm.0.bias", t(a.n_embd))
    w.add_tensor("mm.2.weight", t(a.n_embd, a.n_embd))
    w.add_tensor("mm.2.bias", t(a.n_embd))

    w.write_header_to_file()
    w.write_kv_data_to_file()
    w.write_tensors_to_file()
    w.close()
    print(f"{a.salida}: {n_parches} parches por imagen, {a.n_embd} de embedding")


if __name__ == "__main__":
    main()
