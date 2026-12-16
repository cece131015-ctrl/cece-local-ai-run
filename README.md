# Datos de prueba de cece-local-ai-run

Modelos GGUF diminutos con pesos al azar (vocabulario de 128 tokens; `prueba-moe-F16.gguf` y `hibrido-prueba-F16.gguf`, este con capas recurrentes DeltaNet, tienen un tokenizador real para probar el chat del motor propio) y las salidas de referencia de llama.cpp
(`ref-*.bin`) para comprobar que el motor propio da lo mismo. Los usa `.github/workflows/pruebas.yml` en Windows, macOS
y Linux; esta rama no se descarga al instalar.

`vision/mmproj-prueba-F32.gguf`: proyector de imágenes (CLIP + MLP, tipo LLaVA) diminuto y al azar para `prueba-moe-F16.gguf` (embeddings de 64), hecho con `scripts/crear_mmproj_prueba.py`. Prueba la visión del modo agente con llama.cpp.
