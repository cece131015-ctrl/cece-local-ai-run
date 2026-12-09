# Carpeta de modelos

Aquí no hay modelos: esta carpeta del repositorio solo explica dónde van. Los `.gguf` no se suben a GitHub.

Todos los modelos viven en la carpeta `Modelos` dentro de la de datos del programa, y arrancan desde ahí:

- Windows: `%LOCALAPPDATA%\cece-local-ai\Modelos` (por ejemplo `C:\Users\<tú>\AppData\Local\cece-local-ai\Modelos`)
- Linux: `~/.local/share/cece-local-ai/Modelos` · macOS: `~/Library/Application Support/cece-local-ai/Modelos`

Lo que descargas con `cece-local-ai-run instalar <modelo>` se guarda ahí. Si dejas un `.gguf` a mano en esa carpeta, aparece en `cece-local-ai-run modelos` y se usa por su nombre. Con `CECE_MODELOS=esta/carpeta` el programa usa otra.

Los chats, los recuerdos y los datos del usuario van aparte, en la carpeta `UserAndChats` (con `CECE_USUARIO` la cambias).
