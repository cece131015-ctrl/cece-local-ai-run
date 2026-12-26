// ---------- 📡 Talking to Cece without «Failed to fetch».  If it doesn't answer (it's opening again, the computer woke up, the Wi-Fi changed), it
// waits for it and tries again by itself.  What changes things carries a number, so doing it twice does it once.
const RED = {hola: "/health", bien: 0, vida: "", espera: null, cambio: null};
async function hola(ms = 2500) {
  try {
    const r = await fetch(RED.hola, {cache: "no-store", signal: AbortSignal.timeout(ms)}); if (!r.ok) return false;
    const j = await r.json(); RED.bien = performance.now();
    if (RED.vida && j.vida && j.vida !== RED.vida) { RED.vida = j.vida; RED.cambio?.(); }
    RED.vida = j.vida || RED.vida; return true;
  } catch { return false; }
}
function avisoRed(t) {
  let e = document.getElementById("aviso-red");
  if (!e) { e = document.createElement("div"); e.id = "aviso-red"; e.setAttribute("role", "status"); document.body.appendChild(e); }
  e.textContent = t; e.hidden = !t;
}
// One wait for everybody: the notice stays until Cece is back.
function volver() {
  return RED.espera ||= (async () => {
    const t0 = performance.now(); let dicho = false;
    for (let i = 0; ; i++) {
      if (await hola(i ? 3500 : 2000)) break;
      if (performance.now() - t0 > 900) avisoRed(RED.texto || "Cece isn't answering. Trying again…");
      if (!dicho && performance.now() - t0 > 12000) { dicho = true; RED.perdido?.(); }
      await new Promise(r => setTimeout(r, Math.min(2500, 400 + 300 * i)));
    }
    avisoRed(""); RED.espera = null;
  })();
}
const cortado = t => Object.assign(new Error(t), {red: true});
async function pedir(ruta, o = {}) {
  const manda = (o.method || "GET") !== "GET";
  if (manda) o = {...o, headers: {...o.headers, "X-Cece-Vez": Date.now().toString(36) + Math.random().toString(36).slice(2)}};
  if (manda && performance.now() - RED.bien > 5000 && !await hola()) await volver();  // (after a while without using it: is it still there?)
  for (let vez = 0; ; vez++) {
    const vida = RED.vida;
    try {
      const r = await fetch(ruta, o); RED.bien = performance.now();
      if (vez && r.status === 409 && (await r.clone().text()).includes("already received")) throw cortado("It was done, but the connection was cut before the answer came.");
      return r;
    } catch (e) {
      if (e.name === "AbortError" || e.red) throw e;
      await volver();
      if (RED.vida !== vida && manda) throw cortado("Cece was closed on the computer and it's open again. Try it again.");
      if (vez >= 2) throw cortado("The connection keeps being cut. Try it again.");
    }
  }
}
addEventListener("offline", () => avisoRed("There's no network."));
addEventListener("online", () => { if (!RED.espera) avisoRed(""); });
document.addEventListener("visibilitychange", () => { if (!document.hidden && performance.now() - RED.bien > 4000) hola(3000).then(ok => { if (!ok) volver(); }); });
