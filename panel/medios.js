// ---------- 🎬 The videos and the files of this computer, and the player (src/medios.hpp).  The same here and on the phone.
const rutaDe = (r, mas = "") => "/movil/archivo?ruta=" + encodeURIComponent(r) + mas, mini = r => "/movil/miniatura?ruta=" + encodeURIComponent(r);
const hms = s => { s = Math.max(0, Math.floor(s || 0)); const h = Math.floor(s / 3600), m = Math.floor(s / 60) % 60, x = String(s % 60).padStart(2, "0"); return h ? h + ":" + String(m).padStart(2, "0") + ":" + x : m + ":" + x; };
const tamano = b => b == null ? "" : b >= 1e6 ? gb(b) : Math.max(1, Math.round(b / 1024)) + " KB";
// «The.Movie.2024.1080p.WEB-DL.x264-GRP» → «The Movie (2024)»; «Show S01E02» → its series.
function titular(n) {
  let t = n.replace(/[._]+/g, " ").replace(/\[[^\]]*\]/g, " ");
  const s = t.match(/^(.*?)[\s-]*(?:s(\d{1,2})\s*e(\d{1,3})|(\d{1,2})x(\d{2,3}))\b(.*)$/i), corta = x => x.replace(/\b(2160p|1080p|720p|480p|4k|uhd|hdr\d*|web[ -]?dl|webrip|blu-?ray|bdrip|brrip|dvdrip|hdtv|x26[45]|h ?26[45]|hevc|aac\S*|ac3|dts\S*|ddp?\d*|castellano|latino|dual|spanish|english|multi)\b.*$/i, "").replace(/[\s([-]+$/, "").trim();
  if (s && s[1].trim()) return {serie: corta(s[1]), t: +(s[2] || s[4]), e: +(s[3] || s[5]), titulo: `S${s[2] || s[4]} · E${+(s[3] || s[5])}` + (corta(s[6]).replace(/^[\s-]+/, "") ? " · " + corta(s[6]).replace(/^[\s-]+/, "") : "")};
  const y = t.match(/^(.+?)[\s(]+((?:19|20)\d\d)\b(?!p)/); return {titulo: y ? corta(y[1]) + " (" + y[2] + ")" : corta(t) || n};
}
const MED = {videos: null, ruta: "", cosas: [], serie: ""};
const empezado = v => v.visto && v.visto.t > 20 && v.visto.dura > 0 && v.visto.t < v.visto.dura * .95;
function tarjetaVideo(v, i) {
  const x = titular(v.nombre), p = empezado(v) ? Math.round(100 * v.visto.t / v.visto.dura) : 0;
  return `<button class="peli" data-i="${i}"><div class="cartel">${icono("video")}<img loading="lazy" alt="" src="${esc(mini(v.ruta))}" onerror="this.remove()">${v.visto?.dura ? `<span class="chapa">${hms(v.visto.dura)}</span>` : ""}${p ? `<i class="por" style="width:${p}%"></i>` : ""}</div>` +
    `<b>${esc(x.serie && !MED.serie ? x.serie + " · " + x.titulo : x.titulo)}</b><small>${esc([p ? hms(v.visto.dura - v.visto.t) + " left" : tamano(v.bytes), v.carpeta || v.sitio].filter(Boolean).join(" · "))}</small></button>`;
}
async function cargarVideos(deNuevo) {
  const z = $("#vid-lista"); if (!MED.videos || deNuevo === true) z.innerHTML = '<p class="tenue">Looking for the videos of this computer…</p>';
  try { MED.videos = (await api("/api/movil/videos" + (deNuevo === true ? "?de_nuevo=1" : ""))).videos; pintarVideos(); } catch (e) { z.innerHTML = `<p class="tenue">✗ ${esc(e.message)}</p>`; }
}
function pintarVideos() {
  const q = $("#vid-busca").value.trim().toLowerCase(), z = $("#vid-lista"), todos = MED.videos || [];
  let l = todos.map((v, i) => ({v, i, x: titular(v.nombre)})).filter(o => !q || (o.v.nombre + " " + o.v.carpeta).toLowerCase().includes(q)), h = "";
  if (!todos.length) { z.innerHTML = `<div class="vacio" style="margin-top:12vh;font-size:22px">No videos yet<small>Put them in your Videos or Downloads folder${MOVIL ? ", or upload them from Files" : ""}.</small></div>`; return; }
  if (MED.serie) {
    l = l.filter(o => o.x.serie === MED.serie).sort((a, b) => a.x.t - b.x.t || a.x.e - b.x.e);
    h = `<div class="migas"><button data-serie="">Videos</button>›<button>${esc(MED.serie)}</button></div><div class="pelis">${l.map(o => tarjetaVideo(o.v, o.i)).join("")}</div>`;
  } else {
    const sigue = l.filter(o => empezado(o.v)).sort((a, b) => (b.v.visto.cuando || "").localeCompare(a.v.visto.cuando || "")).slice(0, 12), series = new Map();
    for (const o of l) if (o.x.serie) { if (!series.has(o.x.serie)) series.set(o.x.serie, []); series.get(o.x.serie).push(o); }
    if (sigue.length) h += `<h2>Continue watching</h2><div class="med-fila">${sigue.map(o => tarjetaVideo(o.v, o.i)).join("")}</div>`;
    const sr = [...series].filter(([, e]) => e.length > 1), suyos = new Set(sr.map(([s]) => s));
    if (sr.length) h += `<h2>Series</h2><div class="med-fila">${sr.map(([s, e]) => `<button class="peli" data-serie="${esc(s)}"><div class="cartel">${icono("video")}<img loading="lazy" alt="" src="${esc(mini(e[0].v.ruta))}" onerror="this.remove()"><span class="chapa">${e.length} episodes</span></div><b>${esc(s)}</b></button>`).join("")}</div>`;
    const resto = l.filter(o => !suyos.has(o.x.serie)), caben = MED.mas ? resto : resto.slice(0, 120);
    if (resto.length) h += `<h2>${sigue.length || sr.length ? "All" : resto.length + " videos"}</h2><div class="pelis">${caben.map(o => tarjetaVideo(o.v, o.i)).join("")}</div>` + (caben.length < resto.length ? `<p><button class="btn" id="vid-mas">Show the other ${resto.length - caben.length}</button></p>` : "");
    if (!l.length) h = '<p class="tenue">Nothing with that name.</p>';
  }
  z.innerHTML = h; const mas = $("#vid-mas"); if (mas) mas.onclick = () => { MED.mas = true; pintarVideos(); };
}
function abrirVideo(i) {
  const v = MED.videos[i], s = titular(v.nombre).serie;
  const lista = s ? MED.videos.map(x => ({x, k: titular(x.nombre)})).filter(o => o.k.serie === s).sort((a, b) => a.k.t - b.k.t || a.k.e - b.k.e).map(o => o.x) : [v];
  reproducir(v, lista);
}
document.addEventListener("click", e => {
  const b = e.target.closest?.("#vid-lista [data-i],#vid-lista [data-serie]"); if (!b) return;
  if (b.dataset.i) abrirVideo(+b.dataset.i); else { MED.serie = b.dataset.serie; pintarVideos(); $("main").scrollTop = 0; }
});
// ---------- files
const ICONO_DE = {carpeta: "carpeta", video: "video", audio: "musica", foto: "foto", archivo: "doc"};
async function cargarSitios() {
  try {
    const r = await api("/api/movil/sitios"); MED.sitios = r.sitios;
    $("#arc-sitios").innerHTML = r.sitios.map(s => `<button data-r="${esc(s.ruta)}">${icono(s.icono)} ${esc(s.nombre)}${s.libre ? ` <small class="tenue">${gb(s.libre)} free</small>` : ""}</button>`).join("");
    $("#arc-aviso").textContent = r.por_que_no ? "Only the library: the rest of the computer is " + r.por_que_no : "";
    $("#arc-sitios").onclick = e => { const b = e.target.closest("button"); if (b) abrirCarpeta(b.dataset.r); };
    const primera = MED.ruta || (r.sitios.find(s => s.nombre === "Videos") || r.sitios[0]).ruta; abrirCarpeta(primera);
  } catch (e) { toast(e.message, true); }
}
async function abrirCarpeta(ruta) {
  let r; try { r = await api("/api/movil/biblioteca?ruta=" + encodeURIComponent(ruta)); } catch (e) { return toast(e.message, true); }
  MED.ruta = ruta; MED.cosas = r.cosas; const enPc = ruta.startsWith("pc:");
  const sitio = [...(MED.sitios || [])].filter(s => s.ruta ? ruta === s.ruta || ruta.startsWith(s.ruta.replace(/\/$/, "") + "/") : !enPc).sort((a, b) => b.ruta.length - a.ruta.length)[0];
  document.querySelectorAll("#arc-sitios button").forEach(b => b.classList.toggle("ac", !!sitio && b.dataset.r === sitio.ruta));
  const base = sitio ? sitio.ruta : "", resto = ruta.slice(base.length).split("/").filter(Boolean); let va = base.replace(/\/$/, "");
  $("#arc-migas").innerHTML = [[base, sitio ? sitio.nombre : "Library"], ...resto.map(p => [va = va ? va + "/" + p : p, p])].map(([u, n]) => `<button data-r="${esc(u)}">${esc(n)}</button>`).join("›");
  const fotos = r.cosas.filter(x => x.tipo === "foto"), otras = r.cosas.filter(x => x.tipo !== "foto");
  $("#arc-fotos").innerHTML = fotos.slice(0, 600).map(x => `<button data-n="${r.cosas.indexOf(x)}" aria-label="${esc(x.nombre)}"><img loading="lazy" alt="" src="${esc(mini(x.ruta))}"></button>`).join("");
  $("#arc-lista").innerHTML = otras.map(x => `<div class="a" role="button" tabindex="0" data-n="${r.cosas.indexOf(x)}">${icono(ICONO_DE[x.tipo]).replace('class="ico', `class="ico ${x.tipo === "archivo" ? "" : "v"}`)}<span class="n">${esc(x.nombre)}</span>` +
    (x.tipo === "carpeta" ? "" : `<small>${tamano(x.bytes)}</small><button data-que="bajar" aria-label="Download ${esc(x.nombre)}" title="Download">${icono("bajar")}</button>`) + (enPc || (!ruta && x.tipo === "carpeta") ? "" : `<button data-que="borrar" aria-label="Delete ${esc(x.nombre)}" title="Delete">✕</button>`) + "</div>").join("");
  $("#arc-vacia").hidden = r.cosas.length > 0;
}
function abrirCosa(x) {
  if (x.tipo === "carpeta") return abrirCarpeta(x.ruta);
  if (x.tipo === "archivo") { const a = document.createElement("a"); a.href = rutaDe(x.ruta); if (/\.(pdf|txt|md|csv|json|log|srt)$/i.test(x.nombre) && !MOVIL) a.target = "_blank"; else a.href = rutaDe(x.ruta, "&descargar=1"); a.click(); return; }
  reproducir(x, MED.cosas.filter(y => y.tipo === x.tipo));
}
async function tocarArchivos(e) {
  const m = e.target.closest("#arc-migas button"); if (m) return abrirCarpeta(m.dataset.r);
  const f = e.target.closest("[data-n]"); if (!f) return; const x = MED.cosas[+f.dataset.n], b = e.target.closest("[data-que]");
  if (!b) return abrirCosa(x);
  if (b.dataset.que === "bajar") { const a = document.createElement("a"); a.href = rutaDe(x.ruta, "&descargar=1"); a.click(); return; }
  if (!confirm(`Delete «${x.nombre}»? It goes to the library's trash.`)) return;
  try { await api("/api/movil/biblioteca/borrar", {ruta: x.ruta}); abrirCarpeta(MED.ruta); } catch (y) { toast(y.message, true); }
}
function subirArchivos(archivos) {
  if (!archivos.length) return; const fd = new FormData(), x = new XMLHttpRequest(), p = $("#arc-sube"), aqui = MED.ruta;
  for (const f of archivos) fd.append("archivo", f, f.name);
  p.hidden = false; x.upload.onprogress = e => { if (e.lengthComputable) p.firstElementChild.style.width = Math.round(100 * e.loaded / e.total) + "%"; };
  x.onload = () => { p.hidden = true; let j = {}; try { j = JSON.parse(x.responseText); } catch {} if (x.status === 200) { toast("✓ Uploaded"); if (MED.ruta === aqui) abrirCarpeta(aqui); MED.videos = null; } else toast(j.error?.message || "couldn't upload it (" + x.status + ")", true); };
  x.onerror = () => { p.hidden = true; toast("The connection was cut while uploading. Try it again.", true); };
  x.open("POST", "/api/movil/biblioteca/subir?ruta=" + encodeURIComponent(aqui)); x.setRequestHeader("X-Cece-Token", TOKEN); x.send(fd);
}
function prepararArchivos() {
  if (prepararArchivos.hecho) return; prepararArchivos.hecho = true;
  $("#v-archivos").addEventListener("click", tocarArchivos);
  $("#arc-lista").addEventListener("keydown", e => { if (e.key === "Enter" && e.target.dataset.n) abrirCosa(MED.cosas[+e.target.dataset.n]); });
  $("#arc-sube-b").onchange = e => { subirArchivos([...e.target.files]); e.target.value = ""; };
  $("#arc-nueva").onclick = async () => { const n = prompt("Name of the new folder"); if (!n?.trim()) return; const r = MED.ruta; try { await api("/api/movil/biblioteca/carpeta", {ruta: (r ? r.replace(/\/$/, "") + "/" : "") + n.trim()}); abrirCarpeta(r); } catch (e) { toast(e.message, true); } };
}
// ---------- the player.  As it is if the browser can; if not, converted on the fly (only the sound, when that's enough: it costs nothing).
const PUEDE_V = {h264: 'avc1.640028', hevc: 'hvc1.1.6.L120.90', av1: 'av01.0.08M.08', vp9: 'vp09.00.40.08', vp8: 'vp8'}, PUEDE_A = ["aac", "mp3", "opus", "vorbis", "flac"];
function reproducir(x, lista = [x]) {
  document.querySelector(".cine")?.cerrar();
  const c = document.createElement("div"), nombre = titular(x.nombre.replace(/\.[^.]{2,5}$/, "")), n = Math.max(0, lista.findIndex(y => y.ruta === x.ruta)), sig = lista[n + 1], ant = lista[n - 1];
  c.className = "cine"; c.tabIndex = -1; c.setAttribute("role", "dialog"); c.setAttribute("aria-label", x.nombre);
  const titulo = nombre.serie ? nombre.serie + " · " + nombre.titulo : nombre.titulo, bot = (que, ic, t) => `<button data-que="${que}" aria-label="${t}" title="${t}">${icono(ic)}</button>`;
  const volver_ = history.state?.cine; if (!volver_) history.pushState({cine: 1}, "");
  const atras = () => c.cerrar(); addEventListener("popstate", atras);
  if (x.tipo === "foto") {
    c.innerHTML = `<img class="foto" alt="${esc(x.nombre)}" src="${esc(rutaDe(x.ruta))}"><div class="capa"><div class="arriba">${bot("cerrar", "atras", "Close")}<b>${esc(x.nombre)}</b>${bot("bajar", "bajar", "Download")}</div><div class="centro" style="justify-content:space-between;padding:0 10px">${ant ? bot("ant", "izq", "Previous") : "<i></i>"}${sig ? bot("sig", "der", "Next") : "<i></i>"}</div><i></i></div>`;
    c.querySelector(".foto").onerror = e => { if (!e.target.src.includes("miniatura")) e.target.src = mini(x.ruta); };  // (HEIC, for example)
    let x0 = null; c.addEventListener("touchstart", e => { x0 = e.touches[0].clientX; }, {passive: true});
    c.addEventListener("touchend", e => { const d = e.changedTouches[0].clientX - x0; if (Math.abs(d) > 60) hacer(d < 0 ? "sig" : "ant"); }, {passive: true});
  } else {
    const audio = x.tipo === "audio";
    c.innerHTML = `<video playsinline ${audio ? "" : `poster="${esc(mini(x.ruta))}"`}></video>${audio ? `<div class="disco">${icono("musica")}<b>${esc(x.nombre)}</b></div>` : ""}<i class="gira"></i><div class="capa">
      <div class="arriba">${bot("cerrar", "atras", "Close")}<b>${esc(titulo)}</b>${MOVIL && !audio ? bot("pc", "pantalla", "Play it on the computer's screen") : ""}${bot("bajar", "bajar", "Download")}</div>
      <div class="centro">${bot("menos", "menos10", "Back 10 seconds")}<button class="pp" data-que="pp" aria-label="Play or pause">${icono("pausa")}</button>${bot("mas", "mas10", "Forward 10 seconds")}</div>
      <div class="abajo2"><div class="tiempo"><span class="va">0:00</span><input type="range" class="barra-t" min="0" max="1000" value="0" step="1" aria-label="Position"><span class="total">0:00</span></div>
      <div class="mandos">${ant ? bot("ant", "ante", "Previous") : ""}${sig ? bot("sig", "sigue", "Next") : ""}${bot("mudo", "altavoz", "Mute")}<input type="range" class="vol" min="0" max="100" aria-label="Volume"><span class="hueco"></span>${bot("sub", "sub", "Subtitles and sound")}${bot("ajustes", "ajuste", "Speed and quality")}${!audio && document.pictureInPictureEnabled ? bot("pip", "pip", "Small window") : ""}${bot("todo", "todo", "Full screen")}</div></div></div><div class="nota" role="status"></div>`;
  }
  document.body.appendChild(c); c.focus();
  const $c = s => c.querySelector(s), v = $c("video"), quita = new AbortController(), oye = (o, e, f, m) => o.addEventListener(e, f, {signal: quita.signal, ...m});
  let info = {}, desde = 0, modo = "", dura = 0, sonido = 0, alto = 0, subs = -1, arrastra = false, dormido, guardadoEn = 0, avisado;
  const ahora = () => desde + (v?.currentTime || 0), nota = (t, ms = 3500) => { const e = $c(".nota"); e.innerHTML = ""; e.append(...[].concat(t)); clearTimeout(nota.t); if (ms) nota.t = setTimeout(() => e.innerHTML = "", ms); };
  c.cerrar = () => {
    if (!c.isConnected) return; if (v) { apunta(true); v.pause(); v.removeAttribute("src"); v.load(); }
    quita.abort(); removeEventListener("popstate", atras); if (document.fullscreenElement === c) document.exitFullscreen().catch(() => {}); c.remove();
    if (navigator.mediaSession) navigator.mediaSession.metadata = null; if (MED.videos && $("#v-videos.activa")) cargarVideos(); window.CeceApp?.pantalla?.(false);
  };
  const otro = y => { if (!y) return; const d = lista; c.cerrar(); history.replaceState({cine: 1}, ""); reproducir(y, d); };
  function apunta(ya) {
    if (!v || !dura || x.tipo !== "video" || (!ya && performance.now() - guardadoEn < 10000)) return; guardadoEn = performance.now();
    x.visto = {t: ahora(), dura, cuando: new Date().toISOString()}; api("/api/movil/posicion", {ruta: x.ruta, t: ahora(), dura}).catch(() => {});
  }
  function pistas() {
    v.querySelectorAll("track").forEach(t => t.remove()); if (subs < 0 || !info.subtitulos?.[subs]) return;
    const s = info.subtitulos[subs], t = document.createElement("track"); t.kind = "subtitles"; t.label = s.nombre; t.default = true;
    t.src = "/movil/subtitulos?ruta=" + encodeURIComponent(s.ruta) + (s.pista != null ? "&pista=" + s.pista : "") + "&t=" + desde.toFixed(2); v.appendChild(t); t.track.mode = "showing";
  }
  // Where to start, and how: "tal" (the file), "copia" (another wrapper) or "convierte" (another picture).
  function poner(t, como) {
    modo = como; c.classList.add("carga"); $c(".gira").hidden = false; const sigue = !v.paused || !v.src;
    if (como === "tal") { desde = 0; if (!v.src || !v.src.includes("/movil/archivo")) { v.src = rutaDe(x.ruta); pistas(); } v.currentTime = t; }
    else { desde = Math.max(0, t); v.src = "/movil/ver?ruta=" + encodeURIComponent(x.ruta) + "&t=" + desde.toFixed(2) + "&sonido=" + sonido + (como === "copia" ? "&copia=1" : alto ? "&alto=" + alto : ""); pistas(); }
    v.playbackRate = +(guardado("ritmo") || 1); if (sigue) v.play().catch(e => { if (e.name === "NotAllowedError") pintar_(); });
  }
  const ir = t => { t = Math.max(0, dura ? Math.min(dura - .5, t) : t); if (modo === "tal") v.currentTime = t; else { const r = t - desde; let ya = false; for (let i = 0; i < v.buffered.length; i++) ya ||= r >= v.buffered.start(i) && r <= v.buffered.end(i); if (ya) v.currentTime = r; else poner(t, modo); } despierta(); };
  function pintar_() {
    const p = dura ? 100 * ahora() / dura : 0, b = $c(".barra-t"); $c(".pp").innerHTML = icono(v.paused ? "play" : "pausa");
    if (!arrastra) { b.value = 10 * p; b.style.setProperty("--p", p + "%"); $c(".va").textContent = hms(ahora()); }
    b.style.setProperty("--c", (dura && v.buffered.length ? 100 * (desde + v.buffered.end(v.buffered.length - 1)) / dura : 0) + "%"); $c(".total").textContent = hms(dura);
    $c("[data-que=mudo]").innerHTML = icono(v.muted || !v.volume ? "mudo" : "altavoz"); const vo = $c(".vol"); vo.value = v.muted ? 0 : 100 * v.volume; vo.style.setProperty("--p", vo.value + "%"); vo.style.setProperty("--c", "0%");
  }
  function despierta() { c.classList.remove("quieto"); clearTimeout(dormido); dormido = setTimeout(() => { if (v && !v.paused && !$c(".cine-ops") && !arrastra) c.classList.add("quieto"); }, 3000); }
  function menu(que) {
    const ya = $c(".cine-ops"); ya?.remove(); if (ya?.dataset.que === que) return;
    const o = document.createElement("div"); o.className = "cine-ops"; o.dataset.que = que; const l = [];
    const uno = (t, si, f) => { const b = document.createElement("button"); b.textContent = t; b.setAttribute("aria-pressed", !!si); b.onclick = e => { e.stopPropagation(); f(); o.remove(); }; l.push(b); }, cab = t => { const h = document.createElement("h4"); h.textContent = t; l.push(h); };
    if (que === "sub") {
      cab("Subtitles"); uno("Off", subs < 0, () => { subs = -1; guardado("subs", "0"); pistas(); }); (info.subtitulos || []).forEach((s, i) => uno(s.nombre, subs === i, () => { subs = i; guardado("subs", "1"); pistas(); }));
      if ((info.sonidos || []).length > 1) { cab("Sound"); info.sonidos.forEach((s, i) => uno(s.nombre, sonido === i, () => { sonido = i; poner(ahora(), i === 0 && modo === "tal" ? "tal" : info.puede ? "copia" : "convierte"); })); }
    } else {
      cab("Speed"); [.5, .75, 1, 1.25, 1.5, 2].forEach(r => uno(r === 1 ? "Normal" : r + "×", v.playbackRate === r, () => { v.playbackRate = r; guardado("ritmo", r); }));
      if (info.convertir && x.tipo === "video") { cab("Quality"); uno("Original" + (info.alto ? " (" + info.alto + "p)" : ""), !alto, () => { alto = 0; poner(ahora(), info.como); }); [1080, 720, 480].filter(a => !info.alto || a < info.alto).forEach(a => uno(a + "p, for a slow connection", alto === a, () => { alto = a; poner(ahora(), "convierte"); })); }
    }
    o.append(...l); c.appendChild(o);
  }
  function hacer(que) {
    if (que === "cerrar") return history.state?.cine ? history.back() : c.cerrar();
    if (que === "bajar") { const a = document.createElement("a"); a.href = rutaDe(x.ruta, "&descargar=1"); a.click(); return; }
    if (que === "sig") return otro(sig); if (que === "ant") return otro(ant); if (!v) return;
    if (que === "pp") v.paused ? v.play().catch(() => {}) : v.pause();
    else if (que === "menos") ir(ahora() - 10); else if (que === "mas") ir(ahora() + 10);
    else if (que === "mudo") v.muted = !v.muted; else if (que === "sub" || que === "ajustes") return menu(que);
    else if (que === "pip") document.pictureInPictureElement ? document.exitPictureInPicture() : v.requestPictureInPicture().catch(() => {});
    else if (que === "todo") { if (document.fullscreenElement) document.exitFullscreen(); else if (c.requestFullscreen) c.requestFullscreen().then(() => { if (v.videoWidth <= v.videoHeight) return; if (window.CeceApp?.apaisado) CeceApp.apaisado(true); else screen.orientation?.lock?.("landscape").catch(() => {}); }).catch(() => {}); else v.webkitEnterFullscreen?.(); }
    else if (que === "pc") api("/api/movil/en-el-pc", {ruta: x.ruta}).then(() => { v.pause(); nota("Playing on the computer's screen"); }).catch(e => nota(e.message));
    despierta(); pintar_();
  }
  let toque = 0;
  oye(c, "click", e => {
    const b = e.target.closest("[data-que]"); if (b && !b.classList.contains("cine-ops")) return hacer(b.dataset.que); if (e.target.closest(".cine-ops,.abajo2,.nota") || !v) return;
    if ($c(".cine-ops")) return $c(".cine-ops").remove(); const t = performance.now(), tocado = e.pointerType !== "mouse";
    if (t - toque < 300) { toque = 0; if (!tocado) return hacer("todo"); const izq = e.clientX < innerWidth / 2; ir(ahora() + (izq ? -10 : 10)); return nota(izq ? "−10 s" : "+10 s", 700); }
    toque = t; if (!tocado) hacer("pp"); else if (c.classList.contains("quieto")) despierta(); else c.classList.add("quieto");
  });
  oye(c, "pointermove", e => { if (e.pointerType === "mouse") despierta(); });
  oye(document, "keydown", e => {
    if (e.target.closest?.(".cine-ops") && e.key === "Enter") return; const k = {" ": "pp", k: "pp", ArrowLeft: v ? "menos" : "ant", ArrowRight: v ? "mas" : "sig", j: "menos", l: "mas", f: "todo", m: "mudo", c: "sub", Escape: "cerrar", n: "sig", p: "ant"}[e.key];
    if (k === "cerrar" && $c(".cine-ops")) $c(".cine-ops").remove(); else if (k) { if (k !== "cerrar" || !document.fullscreenElement) hacer(k); } else if (v && (e.key === "ArrowUp" || e.key === "ArrowDown")) { v.volume = Math.max(0, Math.min(1, v.volume + (e.key === "ArrowUp" ? .05 : -.05))); v.muted = false; pintar_(); despierta(); } else return;
    e.preventDefault(); e.stopPropagation();
  }, {capture: true});
  if (!v) return c;
  v.volume = guardado("volumen") === "" ? 1 : +guardado("volumen");
  const barra = $c(".barra-t");
  oye(barra, "input", () => { arrastra = true; const t = dura * barra.value / 1000; barra.style.setProperty("--p", barra.value / 10 + "%"); $c(".va").textContent = hms(t); despierta(); });
  oye(barra, "change", () => { arrastra = false; ir(dura * barra.value / 1000); });
  oye($c(".vol"), "input", e => { v.volume = e.target.value / 100; v.muted = false; guardado("volumen", v.volume); });
  for (const e of ["play", "pause", "volumechange", "progress", "timeupdate", "seeked"]) oye(v, e, pintar_);
  oye(v, "timeupdate", () => apunta()); oye(v, "pause", () => { apunta(true); despierta(); window.CeceApp?.pantalla?.(false); }); oye(v, "play", () => { despierta(); window.CeceApp?.pantalla?.(true); });
  oye(v, "waiting", () => $c(".gira").hidden = false); for (const e of ["playing", "canplay", "seeked"]) oye(v, e, () => $c(".gira").hidden = true);
  oye(v, "loadedmetadata", () => { if (modo === "tal" && isFinite(v.duration)) dura = v.duration; if (modo === "tal" && x.tipo === "video" && !v.videoWidth && info.convertir) poner(ahora(), "convierte"); });
  oye(v, "ended", () => { if (dura && ahora() < dura - 8 && modo !== "tal") return poner(ahora(), modo); apunta(true); if (sig) otro(sig); else c.classList.remove("quieto"); });
  oye(v, "error", async () => {
    if (!v.src || !c.isConnected) return; const t = ahora();
    if (!await hola()) { nota("Waiting for the computer…", 0); await volver(); nota(""); if (c.isConnected) poner(t, modo); return; }
    if (modo === "tal" && info.convertir) return poner(t, info.puede ? "copia" : "convierte"); if (modo === "copia") return poner(t, "convierte");
    $c(".gira").hidden = true; nota(info.convertir ? "This file can't be played: it may be broken." : "This format needs ffmpeg on the computer: run the cece installer again.", 0);
  });
  (async () => {
    try { info = await api("/api/movil/info?ruta=" + encodeURIComponent(x.ruta)); } catch (e) { $c(".gira").hidden = true; return nota(e.message, 0); }
    if (!c.isConnected) return; dura = info.duracion || 0;
    const ext = x.ruta.split(".").pop().toLowerCase(), cv = PUEDE_V[info.video], a = info.sonidos?.[0]?.con, suena = !a || PUEDE_A.includes(a);
    info.puede = x.tipo === "audio" || (!!cv && !(info.video === "h264" && info.bits10) && !!v.canPlayType(`video/${/^vp|opus/.test(info.video) ? "webm" : "mp4"}; codecs="${cv}"`));
    const caja = ["mp4", "m4v", "webm", "mov"].includes(ext) || (x.tipo === "audio" && info.directo);
    info.como = !info.convertir || (caja && suena && (info.puede || !info.video)) ? "tal" : info.puede && x.tipo !== "audio" && ["h264", "hevc", "av1"].includes(info.video) ? "copia" : "convierte";
    const n0 = (info.subtitulos || []).findIndex(s => /^(es|spa|cast|español|spanish)/i.test(s.nombre)); subs = guardado("subs") === "1" && info.subtitulos?.length ? Math.max(0, n0) : -1;
    const t0 = x.visto && x.visto.t > 20 && x.visto.t < (x.visto.dura || dura) * .95 ? x.visto.t : 0; poner(t0, info.como); pintar_(); despierta();
    if (t0) { const b = document.createElement("button"); b.textContent = "Start over"; b.onclick = () => { ir(0); nota(""); }; nota(["Where you left it: " + hms(t0), b], 6000); }
    if (navigator.mediaSession) {
      navigator.mediaSession.metadata = new MediaMetadata({title: titulo, artwork: x.tipo === "video" ? [{src: mini(x.ruta)}] : []});
      for (const [k, f] of [["play", () => v.play()], ["pause", () => v.pause()], ["seekbackward", () => hacer("menos")], ["seekforward", () => hacer("mas")], ["nexttrack", sig && (() => otro(sig))], ["previoustrack", ant && (() => otro(ant))]]) try { navigator.mediaSession.setActionHandler(k, f || null); } catch {}
    }
  })();
  return c;
}
