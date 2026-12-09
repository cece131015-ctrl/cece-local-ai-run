-- {{NOMBRE}} · {{HERRAMIENTA}} (Lua) - plugin de cece-local-ai-run
-- Entrada (stdin): JSON con los argumentos; en una cadena de pasos, la salida del paso anterior.  Salida: stdout.
local entrada = io.read("*a") or ""
local texto = entrada:match('"texto"%s*:%s*"([^"]*)"') or entrada
texto = texto:gsub("^%s+", ""):gsub("%s+$", "")
print("Lua recibió: " .. texto)
