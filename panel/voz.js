// ---------- 🎤 Voice.  The microphone button gives orders: what you say goes as a message when you stop talking.  «Live» is a conversation:
// it also answers out loud, and you can cut in.  Both listen and speak in this computer (Qwen3-ASR and Kokoro, src/voz.hpp).
const VOZ = {modo: "", mudo: false, nivel: 0, ruido: .002, antes: [], seguidos: 0, callado: 0, grabando: null, entiende: 0, turno: Promise.resolve(), cola: [], vuelta: 0, dicho: 0, reciente: "", aviso: "", idioma: ""};
const RECONOCE = window.SpeechRecognition || window.webkitSpeechRecognition, dormir = ms => new Promise(r => setTimeout(r, ms));
// Is the voice here?  If it isn't, it asks before downloading it.  "local", "navegador" (the browser's own) or "" (not now).
async function vozLista() {
  const e = await api("/api/voz"); if (e.oir && e.decir) return "local";
  const d = $("#d-voz"); let fin; const p = new Promise(r => fin = r);
  $("#dv-mb").textContent = e.mb > 950 ? (e.mb / 1000).toFixed(1) + " GB" : Math.round(e.mb) + " MB";
  $("#dv-nav").hidden = $("#dv-nav-t").hidden = !RECONOCE;
  const mira = async () => {
    $("#dv-marcha").hidden = false; $("#dv-si").disabled = true;
    for (;;) {
      const x = await api("/api/voz").catch(() => null);
      if (x?.oir && x?.decir) { if (d.open) { d.close(); fin("local"); } else toast("🎤 The voice is ready"); return; }
      if (x && x.bajando < 0) { $("#dv-texto").textContent = "✗ " + ((x.registro || "").trim().split("\n").pop() || "the download failed"); $("#dv-si").disabled = false; return; }
      if (x) { d.querySelector(".barra i").style.width = x.bajando + "%"; $("#dv-texto").textContent = `Downloading… ${Math.round(x.bajando)}%. You can close this: it goes on by itself.`; }
      await dormir(1500);
    }
  };
  $("#dv-si").onclick = async () => { try { await api("/api/voz/instalar", {}); mira(); } catch (x) { toast(x.message, true); } };
  $("#dv-nav").onclick = () => { d.close(); fin("navegador"); };
  $("#dv-no").onclick = () => d.close();
  d.onclose = () => fin("");
  $("#dv-marcha").hidden = true; $("#dv-si").disabled = false; d.showModal(); if (e.bajando >= 0) mira();
  return p;
}
async function abrirMicro() {
  if (window.CeceApp?.microfono) {  // (in the Android app, the phone's own microphone: the browser only gives it to https pages)
    const c = new AudioContext(); await c.resume(); Object.assign(VOZ, {ctx: c, hz: 16000, ruido: .002, antes: [], seguidos: 0, grabando: null, flujo: {getTracks: () => [{stop() { CeceApp.microfono(false); }}]}});
    const si = await new Promise(r => { window.microListo = r; CeceApp.microfono(true); }); if (!si) throw Object.assign(new Error(), {name: "NotAllowedError"});
    return;
  }
  if (!navigator.mediaDevices?.getUserMedia) throw new Error("the browser only gives the microphone to pages of this same computer, or with https");
  const f = await navigator.mediaDevices.getUserMedia({audio: {echoCancellation: true, noiseSuppression: true, autoGainControl: true, channelCount: 1}});
  const c = new AudioContext(); await c.resume();
  const u = URL.createObjectURL(new Blob([`registerProcessor("cece-micro", class extends AudioWorkletProcessor {
    constructor() { super(); this.b = new Float32Array(Math.round(sampleRate / 50)); this.n = 0; }
    process(e) { const x = e[0][0]; if (x) for (let i = 0; i < x.length; i++) { this.b[this.n++] = x[i]; if (this.n === this.b.length) { this.port.postMessage(this.b.slice()); this.n = 0; } } return true; } })`], {type: "text/javascript"}));
  await c.audioWorklet.addModule(u); URL.revokeObjectURL(u);
  const n = new AudioWorkletNode(c, "cece-micro"); c.createMediaStreamSource(f).connect(n); n.connect(c.destination);
  n.port.onmessage = e => oirBloque(e.data);
  Object.assign(VOZ, {flujo: f, ctx: c, hz: c.sampleRate, ruido: .002, antes: [], seguidos: 0, grabando: null});
  f.getAudioTracks()[0].onended = () => { if (VOZ.modo) { toast("🎤 The microphone was unplugged", true); cerrarVoz(); } };
}
// What the Android app hears: 16-bit samples, 16 kHz, in base64.
function oirPcm(b) {
  const t = atob(b), x = new Float32Array(t.length >> 1);
  for (let i = 0; i < x.length; i++) { const y = t.charCodeAt(2 * i) | t.charCodeAt(2 * i + 1) << 8; x[i] = (y > 32767 ? y - 65536 : y) / 32768; }
  for (let i = 0; i + 320 <= x.length; i += 320) oirBloque(x.slice(i, i + 320));
}
// 20 ms of sound: is somebody talking?  Louder than the noise of the room; while it speaks, quite a lot louder (its own voice also gets in).
function oirBloque(x) {
  const v = VOZ; let s = 0; for (const y of x) s += y * y;
  const r = Math.sqrt(s / x.length), pide = Math.max(.007, v.ruido * 3) * (v.suena ? 2.5 : 1);
  v.nivel = Math.max(Math.min(1, r * 9), v.nivel * .85);
  if (v.mudo || !v.modo) { v.antes = []; v.seguidos = 0; v.grabando = null; return; }
  if (!v.grabando) {
    v.ruido = r < v.ruido ? v.ruido * .9 + r * .1 : v.ruido * .998 + r * .002;
    v.antes.push(x); if (v.antes.length > 20) v.antes.shift();
    v.seguidos = r > pide ? v.seguidos + 1 : Math.max(0, v.seguidos - 1);
    if (v.seguidos >= (v.suena ? 12 : 4)) { v.grabando = v.antes; v.antes = []; v.callado = v.seguidos = 0; v.sobre = !!v.suena; if (v.volumen) v.volumen.gain.value = .15; }
    return;
  }
  v.grabando.push(x); v.callado = r > pide * .6 ? 0 : v.callado + 1;
  if (v.callado > 38 || v.grabando.length > 1400) { const g = v.grabando, sobre = v.sobre; v.grabando = null; v.entiende++; v.turno = v.turno.then(() => entender(g, sobre)).catch(() => {}).finally(() => v.entiende--); }
}
function enWav(trozos, hz) {
  const n = trozos.reduce((a, t) => a + t.length, 0), d = new DataView(new ArrayBuffer(44 + 2 * n)), pon = (o, t) => [...t].forEach((c, i) => d.setUint8(o + i, c.charCodeAt(0)));
  pon(0, "RIFF"); d.setUint32(4, 36 + 2 * n, true); pon(8, "WAVEfmt "); d.setUint32(16, 16, true); d.setUint16(20, 1, true); d.setUint16(22, 1, true); d.setUint32(24, hz, true); d.setUint32(28, 2 * hz, true); d.setUint16(32, 2, true); d.setUint16(34, 16, true); pon(36, "data"); d.setUint32(40, 2 * n, true);
  let o = 44; for (const t of trozos) for (const y of t) { d.setInt16(o, Math.max(-1, Math.min(1, y)) * 32767, true); o += 2; }
  return d.buffer;
}
const palabrasDe = t => t.toLowerCase().normalize("NFD").replace(/[\u0300-\u036f]/g, "").match(/[\p{L}\p{N}]+/gu) || [];
async function entender(g, sobre) {
  let j;
  try {
    const r = await pedir("/api/voz/escuchar", {method: "POST", headers: {"X-Cece-Token": TOKEN, "Content-Type": "application/octet-stream"}, body: enWav(g, VOZ.hz)});
    j = await r.json(); if (!r.ok) throw new Error(j.error?.message || r.status);
  } catch (e) { if (VOZ.modo) toast("🎤 " + e.message, true); return; }
  if (!VOZ.modo) return;
  const p = palabrasDe(j.texto), eco = sobre && p.length && p.filter(x => VOZ.reciente.includes(" " + x + " ")).length >= p.length * .7;
  if (!p.length || eco) {  // nobody was talking (or it heard itself): the noise of the room, and it goes on with what it was saying
    if (!p.length) VOZ.ruido = Math.max(VOZ.ruido, Math.min(.03, g.map(t => Math.sqrt(t.reduce((a, y) => a + y * y, 0) / t.length)).sort((a, b) => a - b)[g.length >> 1]));
    if (VOZ.volumen && !VOZ.grabando) VOZ.volumen.gain.value = 1;
    return;
  }
  if (j.idioma) VOZ.idioma = j.idioma;
  await dichoPorVoz(j.texto);
}
async function dichoPorVoz(t) {
  const corto = palabrasDe(t).join(" "), ta = $("#c-texto");
  callar(); $("#vv-dicho").textContent = "“" + t + "”";
  if (/^(para|parate|detente|callate|silencio|basta|stop|shut up|be quiet)$/.test(corto)) { if (enMarcha) api("/api/chats/" + encodeURIComponent(enMarcha) + "/parar", {}).catch(() => {}); return; }
  if (VOZ.modo === "vivo" && /^(cuelga|termina el live|adios cece|hang up|goodbye cece)$/.test(corto)) return cerrarVoz();
  for (let i = 0; i < 150 && controlador && !enMarcha; i++) await dormir(200);  // (the message before is still on its way)
  ta.value = (ta.value.trim() + " " + t).trim(); enviar();
}
// 🔊 What the AI writes, out loud, sentence by sentence while it's still writing.  Not the code.
function decirTexto(todo, fin) {
  if (VOZ.modo !== "vivo") return;
  const t = todo.replace(/```[\s\S]*?(```|$)/g, " ");
  for (let m; (m = t.slice(VOZ.dicho).match(VOZ.dicho ? /^[\s\S]{8,}?(?:[.!?…:]["»”)]*\s|\n)/ : /^[\s\S]{3,}?(?:[.!?…]["»”)]*\s|\n)|^[\s\S]{30,}?[,;:]\s/));) { VOZ.dicho += m[0].length; decirFrase(m[0]); }
  if (fin) { decirFrase(t.slice(VOZ.dicho)); VOZ.dicho = t.length; }
}
function decirFrase(t) {
  if (!/[\p{L}\p{N}]/u.test(t)) return;
  const f = {t}; VOZ.cola.push(f); if (VOZ.bombeo && VOZ.cola.length === 1) f.audio = pedirVoz(t);
  bombear();
}
function decirMira() { if (VOZ.modo === "vivo") decirFrase(VOZ.idioma === "Spanish" ? "Necesito que mires la pantalla." : "I need you to look at the screen."); }
async function pedirVoz(t) {
  if (VOZ.motor === "navegador") return "navegador";
  try {
    const r = await pedir("/api/voz/decir", {method: "POST", headers: {"X-Cece-Token": TOKEN, "Content-Type": "application/json"}, body: JSON.stringify({texto: t.slice(0, 1500), voz: $("#vv-voz").value, idioma: VOZ.idioma === "English" ? "en" : VOZ.idioma === "Spanish" ? "es" : navigator.language})});
    return r.status === 204 ? null : r.ok ? await VOZ.ctx.decodeAudioData(await r.arrayBuffer()) : "navegador";
  } catch { return "navegador"; }
}
async function bombear() {
  if (VOZ.bombeo) return; VOZ.bombeo = true;
  while (VOZ.cola.length && VOZ.modo === "vivo") {
    const f = VOZ.cola.shift(), vuelta = VOZ.vuelta, a = await (f.audio ||= pedirVoz(f.t));
    if (vuelta !== VOZ.vuelta) continue;
    if (VOZ.cola[0]) VOZ.cola[0].audio ||= pedirVoz(VOZ.cola[0].t);  // (the next one gets ready meanwhile)
    if (!a) continue;
    VOZ.reciente = (VOZ.reciente + " " + palabrasDe(f.t).join(" ") + " ").slice(-600);
    await new Promise(bien => {
      if (a === "navegador") {  // (in other languages, or if its voice fails: the one of the system)
        if (!window.speechSynthesis) return bien();
        const u = new SpeechSynthesisUtterance(f.t), l = {Spanish: "es", English: "en", French: "fr", German: "de", Italian: "it", Portuguese: "pt", Catalan: "ca", Chinese: "zh", Japanese: "ja"}[VOZ.idioma]; u.lang = l || navigator.language;
        VOZ.suena = {stop() { speechSynthesis.cancel(); bien(); }}; u.onend = u.onerror = bien; speechSynthesis.speak(u); return;
      }
      const s = VOZ.ctx.createBufferSource(), g = VOZ.volumen = VOZ.ctx.createGain(); s.buffer = a; g.gain.value = VOZ.grabando ? .15 : 1; s.connect(g).connect(VOZ.ctx.destination);
      s.onended = bien; VOZ.suena = s; s.start();
    });
    VOZ.suena = VOZ.volumen = null;
  }
  VOZ.bombeo = false;
}
function callar() { VOZ.vuelta++; VOZ.cola = []; try { VOZ.suena?.stop(); } catch {} VOZ.suena = null; }
// The browser's own service: it also cuts the sentences by itself.
function oirNavegador() {
  const r = VOZ.reconoce = new RECONOCE(); r.lang = navigator.language || "es-ES"; r.continuous = true; r.interimResults = false;
  VOZ.idioma = r.lang.startsWith("es") ? "Spanish" : r.lang.startsWith("en") ? "English" : "";
  r.onresult = e => { for (let i = e.resultIndex; i < e.results.length; i++) if (e.results[i].isFinal && !VOZ.mudo && !VOZ.suena && e.results[i][0].transcript.trim()) dichoPorVoz(e.results[i][0].transcript.trim()); };
  r.onerror = e => { if (["not-allowed", "service-not-allowed", "network", "audio-capture"].includes(e.error)) { toast("🎤 " + (e.error === "network" ? "the browser's voice service doesn't answer" : "the browser doesn't allow the microphone"), true); cerrarVoz(); } };
  r.onend = () => { if (VOZ.modo && VOZ.reconoce === r) try { r.start(); } catch {} };
  r.start();
}
async function abrirVoz(modo) {
  if (VOZ.modo) cerrarVoz();
  if (VOZ.abriendo) return; VOZ.abriendo = true;
  try {
    const motor = await vozLista(); if (!motor) return;
    if (motor === "local") { await abrirMicro(); api("/api/voz/calentar", {decir: modo === "vivo"}).catch(e => { if (VOZ.modo) { toast("🎤 " + e.message, true, 9000); cerrarVoz(); } }); }
    else VOZ.ctx = new AudioContext();
    Object.assign(VOZ, {modo, motor, mudo: false, dicho: 0, reciente: "", aviso: "", idioma: "", nivel: 0});
    if (motor === "navegador") oirNavegador();
    const vivo = modo === "vivo"; $("#chat").classList.toggle("en-vivo", vivo); $("#c-vivo").hidden = !vivo; $("#b-vivo").classList.toggle("activo", vivo);
    $("#c-mic").classList.toggle("ac", !vivo); $("#c-mic").setAttribute("aria-pressed", !vivo); $("#vv-dicho").textContent = "Say “stop” to interrupt it, or just talk over it."; $("#vv-mudo").textContent = "Mute"; $("#vv-mudo").setAttribute("aria-pressed", false);
    if (!vivo) $("#c-texto").placeholder = "Listening: say your order. It goes when you stop talking";
    clearInterval(VOZ.reloj); VOZ.reloj = setInterval(pintarVoz, 100); pintarVoz();
  } catch (e) { VOZ.flujo?.getTracks().forEach(t => t.stop()); toast("🎤 " + (e.name === "NotAllowedError" ? "the microphone isn't allowed: allow it for this page" : e.name === "NotFoundError" ? "there's no microphone" : e.message), true, 7000); }
  finally { VOZ.abriendo = false; }
}
function cerrarVoz() {
  VOZ.modo = ""; callar(); clearInterval(VOZ.reloj); const r = VOZ.reconoce; VOZ.reconoce = null; r?.abort(); VOZ.flujo?.getTracks().forEach(t => { t.onended = null; t.stop(); }); VOZ.ctx?.close().catch(() => {}); VOZ.flujo = VOZ.ctx = null;
  $("#chat").classList.remove("en-vivo"); $("#c-vivo").hidden = true; $("#b-vivo").classList.remove("activo"); $("#c-mic").classList.remove("ac"); $("#c-mic").setAttribute("aria-pressed", false);
  $("#c-texto").placeholder = "Message or run a task, / commands, @ files"; $("#c-texto").focus();
}
function pintarVoz() {
  const v = VOZ, [c, t] = v.mudo ? ["", "Muted"] : v.grabando ? ["oyendo", "I hear you…"] : v.suena ? ["habla", "Speaking"] : v.entiende ? ["piensa", "Understanding…"] : controlador ? ["piensa", v.aviso || "Thinking…"] : ["oye", v.aviso || "I'm listening"];
  const e = $("#c-vivo"); if (e.className !== c) e.className = c; if ($("#vv-estado").textContent !== t) $("#vv-estado").textContent = t;
  e.querySelector(".orbe").style.setProperty("--n", v.mudo ? 0 : v.suena ? .5 + .4 * Math.sin(performance.now() / 160) : v.nivel.toFixed(2));
}
$("#c-mic").onclick = () => VOZ.modo ? cerrarVoz() : abrirVoz("orden");
$("#b-vivo").onclick = () => { if (VOZ.modo === "vivo") return cerrarVoz(); ver("chat"); abrirVoz("vivo"); };
$("#vv-fin").onclick = cerrarVoz;
$("#vv-mudo").onclick = () => { VOZ.mudo = !VOZ.mudo; $("#vv-mudo").textContent = VOZ.mudo ? "Unmute" : "Mute"; $("#vv-mudo").setAttribute("aria-pressed", VOZ.mudo); };
$("#vv-voz").value = guardado("voz") === "hombre" ? "hombre" : "mujer"; $("#vv-voz").onchange = () => guardado("voz", $("#vv-voz").value);
addEventListener("keydown", e => { if (e.key === "Escape" && VOZ.modo === "vivo" && !document.querySelector("dialog[open]")) cerrarVoz(); });
