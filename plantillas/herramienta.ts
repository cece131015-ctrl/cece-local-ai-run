// {{NOMBRE}} · {{HERRAMIENTA}} (TypeScript: Deno, Bun o Node 23.6+) - plugin de cece-local-ai-run
// Entrada (stdin): JSON con los argumentos; en una cadena de pasos, la salida del paso anterior.  Salida: stdout.
declare const process: any;
let entrada = "";
process.stdin.setEncoding("utf8");
process.stdin.on("data", (d: string) => (entrada += d)).on("end", () => {
  let datos: any;
  try { datos = JSON.parse(entrada); } catch { datos = { texto: entrada }; }
  const texto: string = datos && typeof datos === "object" ? String(datos.texto ?? "") : String(datos);
  console.log(`TypeScript recibió: ${texto.trim()}`);
});
