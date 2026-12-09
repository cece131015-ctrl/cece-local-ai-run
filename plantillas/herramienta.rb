# {{NOMBRE}} · {{HERRAMIENTA}} (Ruby) - plugin de cece-local-ai-run
# Entrada (stdin): JSON con los argumentos; en una cadena de pasos, la salida del paso anterior.  Salida: stdout.
require "json"
$stdout.set_encoding("UTF-8")
entrada = $stdin.read.to_s.force_encoding("UTF-8")
datos = (JSON.parse(entrada) rescue { "texto" => entrada })
texto = datos.is_a?(Hash) ? datos["texto"].to_s : entrada
puts "Ruby recibió: #{texto.strip}"
