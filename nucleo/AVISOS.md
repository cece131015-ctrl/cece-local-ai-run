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
| `terceros/vulkan/*`, `terceros/vk_video/*` | Khronos Vulkan-Headers | Apache-2.0, © The Khronos Group Inc. |
| `terceros/nlohmann/*` | nlohmann/json | MIT, © Niels Lohmann |
| Estructura de la cocina (expertos sueltos del SSD, caché en VRAM, el procesador calculando fallos, mirar el enrutador de la capa siguiente) | Strata (diseño) | — |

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

Los shaders de `src/kernels/vulkan/matvec.comp` son propios (las fórmulas de descuantización siguen a ggml). `spirv.h`
se genera con `src/kernels/vulkan/generar_spirv.sh` (hace falta `glslc` solo para regenerarlo).
