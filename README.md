# Datos de prueba de cece-local-ai-run

Modelos GGUF diminutos con pesos al azar (vocabulario de 128 tokens; `prueba-moe-F16.gguf` y `hibrido-prueba-F16.gguf`, este con capas recurrentes DeltaNet, tienen un tokenizador real para probar el chat del motor propio) y las salidas de referencia de llama.cpp
(`ref-*.bin`) para comprobar que el motor propio da lo mismo. Los usa `.github/workflows/pruebas.yml` en Windows, macOS
y Linux; esta rama no se descarga al instalar.
