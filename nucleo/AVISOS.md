# Avisos: de dónde viene lo copiado

El motor propio (`nucleo/`) es código de cece-local-ai-run. Para dar exactamente los mismos números que llama.cpp se
han copiado (y renombrado, para que puedan convivir con la ggml que trae llama.cpp) estas piezas:

| Qué | De dónde | Licencia |
| --- | --- | --- |
| `src/quant/decuant_ggml.c`, `src/quant/ggml/*` (descuantización y productos de ggml-cpu, cabeceras de ggml) | [ggml / llama.cpp](https://github.com/ggml-org/llama.cpp) | MIT, © The ggml authors |
| `src/quant/ggml/ggml_puente.c` (cuantizadores de 8 bits de `ggml-quants.c`) | ggml | MIT, © The ggml authors |
| `src/tokenizador/unicode*` | llama.cpp (`src/unicode*`) | MIT, © The ggml authors |
| `src/charla/jinja/*`, `src/charla/json.*` | llama.cpp (`common/jinja`, `common/json`) | MIT, © The ggml authors |
| Fórmulas de los modelos (RoPE/YaRN, MoE, Gated DeltaNet, MLA) | llama.cpp (`src/models/*`, `src/llama-graph.cpp`) | MIT, © The ggml authors |
| `src/quant/ggml/repack_x86.cpp`, `src/quant/ggml/repack_cece.h` (núcleos "repack" de 8 filas x 4 tokens con AVX2 y los reordenadores de bloques; generados por `scripts/extraer_repack.py`) | ggml (`ggml-cpu/arch/x86/repack.cpp`, `ggml-cpu/repack.{h,cpp}`) | MIT, © The ggml authors |
| `src/quant/ggml/llamafile/sgemm_cece.cpp`, `sgemm.h` (tinyBLAS, copiado sin cambios tras un puente de nombres) | llama.cpp (`ggml-cpu/llamafile/sgemm.cpp`), de [llamafile](https://github.com/Mozilla-Ocho/llamafile) | MIT, © 2024 Mozilla Foundation |
| `ggml_v_expf` en `src/kernels/cpu/simd_avx2.cpp` (exponencial con AVX2 y con AVX-512) y la forma del softmax | ggml (`ggml-cpu/vec.h`, `vec.cpp`) | MIT, © The ggml authors |
| `src/cocina/prefill/cpu_split.hpp` (reparto CPU/gráfica de los expertos al leer el prompt) y `src/cocina/prefill/chunk_plan.hpp` (trozos del prompt), copiados tal cual; los precios fijos del reparto salen de `src/models/hy4flash/session.cpp` | [Basalt](https://github.com/jesdga95/basalt) (`include/basalt/prefill/`) | MIT, © 2026 Jesús Gulfo |
| `terceros/vulkan/*`, `terceros/vk_video/*` | Khronos Vulkan-Headers | Apache-2.0, © The Khronos Group Inc. |
| `src/compactar.hpp` del programa (fuera de `nucleo/`): el método de compactación, la plantilla del resumen y el aviso de "solo referencia", traducidos y adaptados | [Hermes Agent](https://github.com/NousResearch/hermes-agent) (`agent/context_compressor.py`) | MIT, © 2025 Nous Research (el texto de su licencia va en el propio archivo) |
| `lector-ik/`: se descarga y compila un commit fijo al compilar (no se copia aquí) | [ik_llama.cpp](https://github.com/ikawrakow/ik_llama.cpp) | MIT, © The ggml authors e Iwan Kawrakow |
| El paquete ya compilado para Windows (`cece-windows-x64.zip`): llama.cpp y sus bibliotecas (`llama*.dll`, `ggml*.dll`, `mtmd.dll`), cpp-httplib y stb | [llama.cpp](https://github.com/ggml-org/llama.cpp) | MIT, © The ggml authors (los textos, en `LICENCIAS.txt`) |
| Cece Gigant Model Motor: `cece-gigant` (en el paquete, o compilado de su código por el instalador) | [Magnitude](https://github.com/magnitudedev/magnitude) | Apache-2.0 (el texto, en `LICENSE-magnitude.txt`). Modificado: `cmake/magnitude.patch` añade elegir varias gráficas, decir cuáles ve y contar lo que pesa la parte de cada una; aquí se llama de otra forma |
| LocalMaxxer: `cece-localmaxxer` (en el paquete, o compilado de su código por el instalador) | [LocalMaxxer](https://github.com/LocalMaxxer/LocalMaxxer) (solo su carpeta `engine/`) | MIT, © 2026 LocalMaxxer (el texto, en `LICENSE-localmaxxer.txt`). Modificado: `cmake/localmaxxer/` le pone delante un servidor de Cece y le deja abrir cualquier `.gguf` |
| `rust/`: `serde_json`, `flate2` y lo que usan (se bajan de crates.io al compilar) | [serde-rs/json](https://github.com/serde-rs/json), [flate2-rs](https://github.com/rust-lang/flate2-rs) | MIT o Apache-2.0 |
| `runtime/` (NVRTC 12.9: se descarga de [PyPI](https://pypi.org/project/nvidia-cuda-nvrtc-cu12/), no va en el paquete) | NVIDIA | La licencia del CUDA Toolkit (el texto, en `runtime/NVRTC-LICENSE.txt`) |
| Cloud Auto (`src/uso_ia.hpp`): la idea de juntar varias API en una (límites por clave y pasar a la siguiente) y las direcciones de algunas empresas; el código es propio | [FreeLLMAPI](https://github.com/tashfeenahmed/freellmapi) | MIT, © 2026 Tashfeen Ahmed |
| `terceros/qrcodegen/*` | [QR Code generator](https://www.nayuki.io/page/qr-code-generator-library) | MIT, © Project Nayuki |
| `terceros/nlohmann/*` | nlohmann/json | MIT, © Niels Lohmann |
| `src/cocina/adivino/router_lookahead_v2.hpp` (adivino de L+1 y L+2) y `src/cocina/adivino/page_cache_drop.hpp` (devolver la caché de archivos), copiados tal cual | [Strata](https://github.com/Niko1221/Strata) (`engine/include/strata/core/`) | MIT, © 2026 Niko1221, Harin Mani Karri y los colaboradores de Strata |
| Estructura y reglas de la cocina (expertos sueltos del SSD, caché en VRAM, la CPU calculando los fallos a la vez, presupuesto de subidas con poca VRAM, perfil de expertos #477) | Strata (diseño, `expert_cache.hpp`, `low_vram_rules.hpp`) | MIT |

Strata ("Copyright (c) 2026 Niko1221 and the Strata contributors"), Basalt ("Copyright (c) 2026 Jesús Gulfo") y
tinyBLAS/llamafile ("Copyright 2024 Mozilla Foundation") se distribuyen con la licencia MIT, con el mismo texto que la
de abajo.

Texto de la licencia MIT de llama.cpp/ggml:

```
MIT License

Copyright (c) 2023-2026 The ggml authors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

Los shaders de `src/kernels/vulkan/matvec.comp` y `matmul.comp` (y `descuantizar.glsl`) son propios (las fórmulas de descuantización siguen a ggml). `spirv.h`
se genera con `src/kernels/vulkan/generar_spirv.sh` (hace falta `glslc` solo para regenerarlo).
