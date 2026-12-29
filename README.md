# Datos de prueba de cece-local-ai-run

Modelos GGUF diminutos con pesos al azar (vocabulario de 128 tokens; `prueba-moe-F16.gguf` y `hibrido-prueba-F16.gguf`, este con capas recurrentes DeltaNet, tienen un tokenizador real para probar el chat del motor propio) y las salidas de referencia de llama.cpp
(`ref-*.bin`) para comprobar que el motor propio da lo mismo. Los usa `.github/workflows/pruebas.yml` en Windows, macOS
y Linux; esta rama no se descarga al instalar.

`vision/mmproj-prueba-F32.gguf`: proyector de imágenes (CLIP + MLP, tipo LLaVA) diminuto y al azar para `prueba-moe-F16.gguf` (embeddings de 64), hecho con `scripts/crear_mmproj_prueba.py`. Prueba la visión del modo agente con llama.cpp.

`lmx-qwen35moe-Q4_K_M.gguf`: un `qwen35moe` diminuto y al azar (2 capas, 2 expertos, vocabulario de 128 fichas con ASCII), para comprobar que LocalMaxxer escribe lo mismo que el motor propio. Sale de `test-llama-archs` de llama.cpp, con otro tokenizador y pasado a Q4_K_M.

`lmx-qwen35moe-mezcla.gguf`: como `lmx-qwen35moe-Q4_K_M.gguf`, pero cada parte de un experto con su formato (Q2_K, Q3_K, Q4_K, IQ3_XXS, IQ4_XS e IQ3_S), para lo que Cece le añade a LocalMaxxer.

`lmx-qwen35moe-4bits.gguf`: como `lmx-qwen35moe-mezcla.gguf`, pero con las matrices que no son de expertos en IQ4_XS, para las que se quedan en 4 bits en la gráfica.
