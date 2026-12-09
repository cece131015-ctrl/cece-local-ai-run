// calcular (JavaScript): solo números y operadores, nada más se ejecuta
let e = "";
process.stdin.setEncoding("utf8");
process.stdin.on("data", (d) => (e += d)).on("end", () => {
  let x = "";
  try { x = String(JSON.parse(e).expresion ?? ""); } catch { x = e; }
  x = x.replace(/,/g, ".").replace(/\^/g, "**");
  if (!x.trim() || !/^[0-9+\-*/%().\s]*$/.test(x)) { console.log("error: solo números y + - * / % ^ ( )"); return; }
  try {
    const r = Function(`"use strict"; return (${x});`)();
    console.log(typeof r === "number" && Number.isFinite(r) ? String(r) : "error: el resultado no es un número finito");
  } catch { console.log("error: expresión mal escrita"); }
});
