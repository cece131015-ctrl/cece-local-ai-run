<?php
// {{NOMBRE}} · {{HERRAMIENTA}} (PHP) - plugin de cece-local-ai-run
// Entrada (stdin): JSON con los argumentos; en una cadena de pasos, la salida del paso anterior.  Salida: stdout.
$entrada = stream_get_contents(STDIN);
$datos = json_decode($entrada, true);
$texto = is_array($datos) ? ($datos["texto"] ?? "") : $entrada;
echo "PHP recibió: " . trim((string) $texto) . "\n";
