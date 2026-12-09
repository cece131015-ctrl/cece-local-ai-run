// {{NOMBRE}} · {{HERRAMIENTA}} (JavaScript / Node) - plugin de cece-local-ai-run
// Entrada (stdin): JSON con los argumentos; en una cadena de pasos, la salida del paso anterior.  Salida: stdout.
let entrada = "";
process.stdin.setEncoding("utf8");
process.stdin.on("data", (d) => (entrada += d)).on("end", () => {
  let datos;
  try { datos = JSON.parse(entrada); } catch { datos = { texto: entrada }; }
  const texto = datos && typeof datos === "object" ? (datos.texto ?? "") : String(datos);
  console.log(`JavaScript recibió: ${String(texto).trim()}`);
});
