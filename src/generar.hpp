// generar.hpp - 🎨 El agente crea imágenes, audio, vídeo y PDF.
//
//   · Imagen: con IA (Stable Diffusion local con stable-diffusion.cpp, o la API de OpenAI o de Google si hay clave) o
//     dibujada exacta por el propio modelo en SVG o HTML (iconos, logos, diagramas, gráficas, carteles…), que se pinta
//     con un navegador oculto.
//   · Audio: voz a partir de un texto (la voz del sistema: Windows, `say` en macOS, espeak-ng en Linux; o la API de
//     OpenAI).
//   · Vídeo: una animación en HTML/CSS/JS grabada fotograma a fotograma con un reloj virtual (siempre igual, sin
//     saltos), o un pase de imágenes; con audio si se quiere.  Lo monta ffmpeg (MP4, WebM o GIF).
//   · PDF: un documento en HTML impreso a PDF.
//
// Lo que sale va a donde diga el modelo (cualquier carpeta) o a UserAndChats/projects.
#pragma once

#include "adjuntos.hpp"
#include "agentes.hpp"
#include "equipo.hpp"
#include "motor_remoto.hpp"
#include "navegador.hpp"
#include "util.hpp"

#include <functional>
#include <sstream>
#include <string>
#include <vector>

namespace cece {
namespace generar {

using json = nlohmann::json;

struct Hecho {
    std::string texto;   // lo que se hizo, o «ERROR: …»
    std::string imagen;  // una imagen para que el modelo vea el resultado (si ve)
    std::string archivo{};  // lo que se ha creado
};

inline Hecho mal(const std::string & e) { return {"ERROR: " + e, ""}; }

inline thread_local fs::path g_en;  // (la carpeta del proyecto en el que se trabaja)
inline fs::path carpeta() { return g_en.empty() ? carpeta_proyectos() : g_en; }

// Dónde va: lo que pidió el modelo (con la extensión de siempre si no trae) o projects/TIPO-FECHA.ext.
inline fs::path destino(const fs::path & pedido, const std::string & tipo, const std::string & ext) {
    fs::path p = pedido;
    if (p.empty()) p = carpeta() / (tipo + "-" + ahora("%Y%m%d-%H%M%S") + "-" + id_aleatorio("", 4) + ext);
    else if (!p.has_extension()) p += ext;
    std::error_code ec;
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    return p;
}
inline std::string ext_de(const fs::path & p) { return minus(ruta_txt(p.extension())); }
inline bool hay(const std::string & prog) { return hay_programa(prog, fs::current_path()); }
inline std::string tam(const fs::path & p) {
    std::error_code ec;
    const auto n = fs::file_size(p, ec);
    if (ec) return "?";
    return n >= 1048576 ? fmt("%.1f MB", n / 1048576.0) : fmt("%.0f KB", std::max(1.0, n / 1024.0));
}
inline fs::path temporal(const std::string & ext) { return fs::temp_directory_path() / ("cece-generar-" + id_aleatorio("", 8) + ext); }
// file:///… con lo raro (espacios, tildes…) codificado.
inline std::string url_archivo(const fs::path & p) {
    std::error_code ec;
    std::string a = ruta_txt(fs::absolute(p, ec));
    for (char & c : a) if (c == '\\') c = '/';
    std::string r = "file://";
    if (a.empty() || a[0] != '/') r += '/';
    char b[4];
    for (unsigned char c : a) {
        if (std::isalnum(c) || c == '/' || c == ':' || c == '-' || c == '_' || c == '.' || c == '~') r += (char) c;
        else { std::snprintf(b, sizeof b, "%%%02X", c); r += b; }
    }
    return r;
}

// ------------------------------------------------------------------ con el navegador oculto

// Abre `html` (o la página `url`) en una pestaña oculta de ancho×alto, espera a que cargue y llama a f.  Al acabar
// cierra el navegador oculto (no se queda nada abierto).
inline bool con_pagina(const std::string & html, const std::string & url, int ancho, int alto, bool transparente,
                       const std::string & antes_js, const std::function<bool(nav::Pagina &, std::string &)> & f, std::string & err) {
    auto & n = nav::Navegador::oculto();
    if (!n.asegurar(err)) return false;
    struct Apagar {
        ~Apagar() { nav::Navegador::oculto().apagar(); }
    } apagar;
    fs::path tmp;
    std::string dir = url;
    if (!html.empty()) {
        tmp = temporal(".html");
        if (!escribir_archivo(tmp, html)) { err = "couldn't write the temporary page"; return false; }
        dir = url_archivo(tmp);
    }
    struct Borrar {
        fs::path p;
        ~Borrar() {
            std::error_code ec;
            if (!p.empty()) fs::remove(p, ec);
        }
    } borrar{tmp};
    nav::Pestana t;
    if (!n.nueva("about:blank", t, err)) return false;
    nav::Pagina pg;
    if (!pg.conectar(n.puerto(), t.ws, err)) return false;
    pg.llamar("Emulation.setDeviceMetricsOverride", {{"width", ancho}, {"height", alto}, {"deviceScaleFactor", 1}, {"mobile", false}}, err);
    if (transparente) pg.llamar("Emulation.setDefaultBackgroundColorOverride", {{"color", {{"r", 0}, {"g", 0}, {"b", 0}, {"a", 0}}}}, err);
    if (!antes_js.empty()) {  // (sin Page.enable, Chrome no lo pone en la página nueva)
        pg.llamar("Page.enable", json::object(), err);
        pg.llamar("Page.addScriptToEvaluateOnNewDocument", {{"source", antes_js}}, err);
    }
    err.clear();
    if (pg.llamar("Page.navigate", {{"url", dir}}, err).is_null()) return false;
    // Que cargue (imágenes y letras incluidas); sin temporizadores de la página (en los vídeos van con el reloj virtual).
    bool listo = false;
    for (int i = 0; i < 300 && !listo; ++i) {
        const json r = pg.evaluar("document.readyState", err, 5000);
        listo = r.is_string() && r.get<std::string>() == "complete";
        if (!listo) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (!listo) { err = "the page didn't finish loading"; return false; }
    pg.evaluar("document.fonts ? document.fonts.ready.then(() => true) : true", err, 10000);
    err.clear();
    return f(pg, err);
}

inline bool guardar_base64(const json & r, const fs::path & out, std::string & err) {
    if (!r.is_object() || !r.contains("data") || !r["data"].is_string()) {
        if (err.empty()) err = "the browser returned nothing";
        return false;
    }
    if (!escribir_archivo(out, adjuntos::desde_base64(r["data"].get<std::string>()))) { err = "couldn't write " + ruta_txt(out); return false; }
    return true;
}

// 🖌 Una imagen dibujada: SVG o HTML pintados tal cual.
inline Hecho dibujar(const std::string & svg, const std::string & html_in, int ancho, int alto, bool transparente, const fs::path & pedido) {
    std::string html = html_in;
    if (!svg.empty())
        html = "<!doctype html><html><head><meta charset=\"utf-8\"><style>html,body{margin:0;padding:0;background:transparent;overflow:hidden}"
               "svg{display:block;width:100vw;height:100vh}</style></head><body>" + svg + "</body></html>";
    if (html.find("<meta charset") == std::string::npos) html = "<meta charset=\"utf-8\">" + html;
    fs::path out = destino(pedido, "imagen", ".png");
    const std::string e = ext_de(out);
    const bool jpg = e == ".jpg" || e == ".jpeg";
    if (!jpg && e != ".png") out.replace_extension(".png");
    std::string err;
    const bool ok = con_pagina(html, "", ancho, alto, transparente && !jpg, "", [&](nav::Pagina & pg, std::string & er) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));  // (que empiecen las animaciones y transiciones de entrada)
        json o = {{"format", jpg ? "jpeg" : "png"}};
        if (jpg) o["quality"] = 92;
        return guardar_base64(pg.llamar("Page.captureScreenshot", o, er, 30000), out, er);
    }, err);
    if (!ok) return mal("couldn't draw the image: " + err);
    return {"Picture drawn: " + ruta_txt(out) + " (" + std::to_string(ancho) + "x" + std::to_string(alto) + ", " + tam(out) + ").", ruta_txt(out), ruta_txt(out)};
}

// 📄 PDF de un HTML.
inline Hecho pdf(const std::string & html_in, const fs::path & pedido) {
    std::string html = html_in;
    if (html.find("<meta charset") == std::string::npos) html = "<meta charset=\"utf-8\">" + html;
    fs::path out = destino(pedido, "documento", ".pdf");
    if (ext_de(out) != ".pdf") out.replace_extension(".pdf");
    std::string err;
    const bool ok = con_pagina(html, "", 1240, 1754, false, "", [&](nav::Pagina & pg, std::string & er) {
        return guardar_base64(pg.llamar("Page.printToPDF", {{"printBackground", true}, {"preferCSSPageSize", true}, {"paperWidth", 8.27},
                                                            {"paperHeight", 11.69}, {"marginTop", 0.4}, {"marginBottom", 0.4},
                                                            {"marginLeft", 0.4}, {"marginRight", 0.4}}, er, 60000),
                              out, er);
    }, err);
    if (!ok) return mal("couldn't make the PDF: " + err);
    return {"PDF made: " + ruta_txt(out) + " (" + tam(out) + ").", "", ruta_txt(out)};
}

// ------------------------------------------------------------------ vídeo

// Reloj virtual: el tiempo de la página solo avanza cuando se pide (__ceceIr(ms)); así cada fotograma sale exacto
// aunque capturarlo tarde.  requestAnimationFrame, setTimeout/setInterval, Date, performance y las animaciones CSS.
inline constexpr const char * kRelojJs = R"JS((() => {
  let t = 0, id = 0;
  const raf = new Map(), timers = [];
  const t0 = Date.now(), D = Date, rafReal = window.requestAnimationFrame.bind(window);
  // (tras mover el reloj: esperar a que el navegador pinte de verdad, para no capturar el fotograma anterior)
  window.__cecePintado = () => new Promise(r => rafReal(() => rafReal(() => r(true))));
  window.requestAnimationFrame = f => { raf.set(++id, f); return id; };
  window.cancelAnimationFrame = i => raf.delete(i);
  performance.now = () => t;
  Date.now = () => t0 + t;
  window.Date = class extends D { constructor(...a) { if (a.length) super(...a); else super(t0 + t); } static now() { return t0 + t; } };
  window.setTimeout = (f, ms, ...a) => { timers.push({ id: ++id, at: t + (+ms || 0), f, a }); return id; };
  window.setInterval = (f, ms, ...a) => { timers.push({ id: ++id, at: t + Math.max(1, +ms || 0), f, a, cada: Math.max(1, +ms || 0) }); return id; };
  window.clearTimeout = window.clearInterval = i => { const k = timers.findIndex(x => x.id === i); if (k >= 0) timers.splice(k, 1); };
  window.__ceceIr = nt => {
    for (let vueltas = 0; vueltas < 100000; ++vueltas) {
      timers.sort((a, b) => a.at - b.at);
      const x = timers[0];
      if (!x || x.at > nt) break;
      t = x.at;
      if (x.cada) x.at += x.cada; else timers.shift();
      try { typeof x.f === 'function' ? x.f(...x.a) : (0, eval)(x.f); } catch (e) {}
    }
    t = nt;
    const fs = [...raf.values()]; raf.clear();
    for (const f of fs) { try { f(t); } catch (e) {} }
    if (document.getAnimations) for (const a of document.getAnimations()) { try { a.pause(); a.currentTime = t; } catch (e) {} }
    return true;
  };
})();)JS";

// Monta los fotogramas (y el audio) con ffmpeg: MP4 (H.264), WebM o GIF.
inline bool montar(const std::vector<std::string> & entrada, const std::string & audio, const fs::path & out, std::string & err) {
    const std::string e = ext_de(out);
    std::vector<std::string> a = {"ffmpeg", "-hide_banner", "-loglevel", "error", "-y"};
    a.insert(a.end(), entrada.begin(), entrada.end());
    const bool gif = e == ".gif";
    if (!audio.empty() && !gif) a.insert(a.end(), {"-i", audio});
    if (gif)
        a.insert(a.end(), {"-vf", "split[a][b];[a]palettegen[p];[b][p]paletteuse"});
    else if (e == ".webm")
        a.insert(a.end(), {"-c:v", "libvpx-vp9", "-b:v", "0", "-crf", "32", "-pix_fmt", "yuv420p"});
    else
        a.insert(a.end(), {"-c:v", "libx264", "-preset", "veryfast", "-crf", "20", "-pix_fmt", "yuv420p", "-movflags", "+faststart"});
    if (!audio.empty() && !gif) a.insert(a.end(), {"-c:a", e == ".webm" ? "libopus" : "aac", "-b:a", "160k", "-shortest"});
    a.push_back(ruta_txt(out));
    std::string salida;
    const int rc = correr_con_tiempo(a, fs::temp_directory_path(), 1800, salida, 200000);
    std::error_code ec;
    if (rc != 0 || !fs::exists(out, ec)) {
        err = rc == -1 ? "ffmpeg is needed" : "ffmpeg failed: " + cortar(recortar(salida), 300);
        return false;
    }
    return true;
}

inline std::string falta_ffmpeg() {
#if defined(_WIN32)
    return "videos need ffmpeg (winget install Gyan.FFmpeg)";
#elif defined(__APPLE__)
    return "videos need ffmpeg (brew install ffmpeg)";
#else
    return "videos need ffmpeg (apt install ffmpeg)";
#endif
}

// 🎬 Una animación HTML grabada: segundos × fps fotogramas.
inline Hecho animacion(const std::string & html_in, double segundos, int fps, int ancho, int alto, const std::string & audio,
                       const fs::path & pedido) {
    if (!hay("ffmpeg")) return mal(falta_ffmpeg());
    segundos = std::clamp(segundos, 0.2, 300.0);
    fps = std::clamp(fps, 1, 60);
    ancho &= ~1;
    alto &= ~1;
    std::string html = html_in;
    if (html.find("<meta charset") == std::string::npos) html = "<meta charset=\"utf-8\">" + html;
    fs::path out = destino(pedido, "video", ".mp4");
    const std::string e = ext_de(out);
    if (e != ".mp4" && e != ".webm" && e != ".gif" && e != ".mov") out.replace_extension(".mp4");
    const fs::path dir = temporal("");
    std::error_code ec;
    fs::create_directories(dir, ec);
    struct Borrar {
        fs::path p;
        ~Borrar() {
            std::error_code e2;
            fs::remove_all(p, e2);
        }
    } borrar{dir};
    const int n = (int) std::lround(segundos * fps);
    std::string err, foto;
    const bool ok = con_pagina(html, "", ancho, alto, false, kRelojJs, [&](nav::Pagina & pg, std::string & er) {
        for (int i = 0; i < n; ++i) {
            if (hay_que_parar()) { er = "parado"; return false; }
            pg.evaluar("window.__ceceIr && window.__ceceIr(" + fmt("%.3f", i * 1000.0 / fps) + ")", er, 20000);
            pg.evaluar("window.__cecePintado ? window.__cecePintado() : true", er, 5000);
            er.clear();
            const fs::path f = dir / fmt("f%06d.jpg", i);
            if (!guardar_base64(pg.llamar("Page.captureScreenshot", {{"format", "jpeg"}, {"quality", 92}}, er, 30000), f, er)) return false;
            if (i == n / 2) foto = ruta_txt(f);
        }
        return true;
    }, err);
    if (!ok) return mal("couldn't record the animation: " + err);
    // (una imagen del medio para que el modelo vea cómo quedó)
    fs::path vista;
    if (!foto.empty()) {
        vista = carpeta_usuario() / "agente" / "capturas" / ("video-" + ahora("%Y%m%d-%H%M%S") + "-" + id_aleatorio("", 4) + ".jpg");
        fs::create_directories(vista.parent_path(), ec);
        fs::copy_file(foto, vista, fs::copy_options::overwrite_existing, ec);
        if (ec) vista.clear();
    }
    if (!montar({"-framerate", std::to_string(fps), "-i", ruta_txt(dir / "f%06d.jpg")}, audio, out, err)) return mal(err);
    return {"Video recorded: " + ruta_txt(out) + " (" + std::to_string(ancho) + "x" + std::to_string(alto) + ", " + fmt("%.1f", segundos) +
                " s at " + std::to_string(fps) + " fps, " + std::to_string(n) + " frames" + (audio.empty() ? "" : ", with audio") + ", " +
                tam(out) + ")." + (vista.empty() ? "" : " Here's the middle frame."),
            ruta_txt(vista), ruta_txt(out)};
}

// 🖼 Pase de imágenes (cada una `segundos` segundos), centradas en ancho×alto.
inline Hecho pase(const std::vector<fs::path> & imagenes, double segundos, int ancho, int alto, const std::string & audio, const fs::path & pedido) {
    if (!hay("ffmpeg")) return mal(falta_ffmpeg());
    if (imagenes.empty()) return mal("the images are missing");
    std::error_code ec;
    for (const auto & i : imagenes)
        if (!fs::exists(i, ec)) return mal("it doesn't exist: " + ruta_txt(i));
    segundos = std::clamp(segundos, 0.1, 600.0);
    ancho &= ~1;
    alto &= ~1;
    fs::path out = destino(pedido, "video", ".mp4");
    const std::string e = ext_de(out);
    if (e != ".mp4" && e != ".webm" && e != ".gif" && e != ".mov") out.replace_extension(".mp4");
    const fs::path lista = temporal(".txt");
    std::string t;
    auto cita = [](const std::string & s) {
        std::string r;
        for (char c : s) r += c == '\'' ? std::string("'\\''") : std::string(1, c);
        return "'" + r + "'";
    };
    for (const auto & i : imagenes) t += "file " + cita(fs::absolute(i, ec).generic_string()) + "\nduration " + fmt("%.3f", segundos) + "\n";
    t += "file " + cita(fs::absolute(imagenes.back(), ec).generic_string()) + "\n";  // (el último va dos veces: así lo pide ffmpeg)
    if (!escribir_archivo(lista, t)) return mal("couldn't prepare the list");
    const std::string w = std::to_string(ancho), h = std::to_string(alto);
    std::string err;
    const bool ok = montar({"-f", "concat", "-safe", "0", "-i", ruta_txt(lista), "-vf",
                            "scale=" + w + ":" + h + ":force_original_aspect_ratio=decrease,pad=" + w + ":" + h +
                                ":(ow-iw)/2:(oh-ih)/2:color=black,setsar=1,fps=30"},
                           audio, out, err);
    fs::remove(lista, ec);
    if (!ok) return mal(err);
    return {"Video made: " + ruta_txt(out) + " (" + std::to_string(imagenes.size()) + " images, " + fmt("%.1f", segundos) + " s each" +
                (audio.empty() ? "" : ", with audio") + ", " + tam(out) + ").",
            "", ruta_txt(out)};
}

// ------------------------------------------------------------------ por API (OpenAI, Google)

inline std::string url_de(const Proveedor & p) {
    const std::string v = p.var_url && *p.var_url ? recortar(entorno(p.var_url)) : "";
    std::string u = v.empty() ? p.url : v;
    while (u.size() > 1 && u.back() == '/') u.pop_back();
    return u;
}

// curl con la clave en un archivo de configuración (nunca en la línea de órdenes) y la respuesta a un archivo.
// Devuelve el código HTTP (0 si no conectó).
inline int curl_a_archivo(const std::string & url, const std::vector<std::string> & cabeceras, const std::string & cuerpo, const fs::path & salida,
                          std::string & err) {
    CarpetaTemporal tmp;
    if (!tmp.ok()) { err = "couldn't create a temporary folder"; return 0; }
    if (!escribir_archivo(tmp.dir() / "cuerpo.json", cuerpo)) { err = "couldn't write the request"; return 0; }
    std::string cfg = "url = " + comillas_curl(url) + "\nrequest = \"POST\"\n";
    for (const auto & h : cabeceras) cfg += "header = " + comillas_curl(h) + "\n";
    cfg += "data-binary = \"@cuerpo.json\"\noutput = " + comillas_curl(ruta_txt(salida)) +
           "\nsilent\nshow-error\nconnect-timeout = 30\nmax-time = 900\nwrite-out = \"[[HTTP %{http_code}]]\"\n";
    if (!escribir_archivo(tmp.dir() / "curl.cfg", cfg)) { err = "couldn't prepare the request"; return 0; }
    std::error_code ec;
    fs::permissions(tmp.dir() / "curl.cfg", fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
    std::string out;
    const int rc = correr_con_tiempo({"curl", "-K", ruta_txt(tmp.dir() / "curl.cfg")}, tmp.dir(), 920, out, 100000);
    const size_t p = out.rfind("[[HTTP ");
    const int http = p == std::string::npos ? 0 : std::atoi(out.c_str() + p + 7);
    if (rc == -1) err = "curl is needed";
    else if (http == 0) err = "couldn't connect: " + cortar(recortar(out.substr(0, p == std::string::npos ? out.size() : p)), 200);
    return http;
}

inline std::string error_api(const fs::path & f, int http) {
    std::string t;
    leer_archivo(f, t);
    const json j = json::parse(t, nullptr, false);
    std::string m;
    if (j.is_object() && j.contains("error")) {
        const auto & e = j["error"];
        m = e.is_object() ? e.value("message", std::string()) : e.is_string() ? e.get<std::string>() : std::string();
    }
    return "the API answered " + std::to_string(http) + (m.empty() ? std::string() : ": " + cortar(m, 300));
}

// La relación de aspecto más parecida que acepta Gemini.
inline std::string aspecto(int w, int h) {
    static const std::pair<const char *, double> r[] = {{"1:1", 1.0}, {"16:9", 16 / 9.0}, {"9:16", 9 / 16.0}, {"4:3", 4 / 3.0},
                                                        {"3:4", 3 / 4.0}, {"3:2", 1.5},        {"2:3", 2 / 3.0}};
    const double q = h > 0 ? (double) w / h : 1.0;
    const char * mejor = "1:1";
    double d = 1e9;
    for (const auto & [n, v] : r)
        if (std::fabs(std::log(q / v)) < d) d = std::fabs(std::log(q / v)), mejor = n;
    return mejor;
}

// Pone la extensión que de verdad tiene lo que llegó (PNG, JPG o WebP).
inline fs::path con_su_extension(fs::path out, const std::string & datos) {
    const std::string m = adjuntos::mime(datos);
    const std::string e = m == "image/jpeg" ? ".jpg" : m == "image/webp" ? ".webp" : m == "image/png" ? ".png" : "";
    const std::string actual = ext_de(out);
    if (!e.empty() && actual != e && !(e == ".jpg" && actual == ".jpeg")) out.replace_extension(e);
    return out;
}

inline Hecho imagen_api(const std::string & prompt, int ancho, int alto, const std::string & prov_pedido, const std::string & modelo,
                        const fs::path & pedido) {
    std::vector<std::string> ids = prov_pedido.empty() ? std::vector<std::string>{"openai", "google"} : std::vector<std::string>{prov_pedido};
    const Proveedor * p = nullptr;
    std::string clave;
    for (const auto & id : ids) {
        const Proveedor * x = proveedor_buscar(id);
        if (!x || (std::string(x->id) != "openai" && std::string(x->id) != "google")) continue;
        const std::string k = clave_de(*x);
        if (!k.empty()) { p = x; clave = k; break; }
    }
    if (!p) return mal("there's no OpenAI or Google key to create images (cece keys set openai)");
    const fs::path resp = temporal(".json");
    struct Borrar {
        fs::path p;
        ~Borrar() {
            std::error_code ec;
            fs::remove(p, ec);
        }
    } borrar{resp};
    std::string err, b64, mod;
    if (std::string(p->id) == "openai") {
        mod = modelo.empty() ? "gpt-image-2" : modelo;
        json c = {{"model", mod}, {"prompt", prompt}, {"n", 1}, {"size", std::to_string(ancho) + "x" + std::to_string(alto)}};
        const int http = curl_a_archivo(url_de(*p) + "/images/generations", {"Authorization: Bearer " + clave, "Content-Type: application/json"},
                                        c.dump(), resp, err);
        if (http == 0) return mal(err);
        if (http != 200) return mal(error_api(resp, http));
        std::string t;
        leer_archivo(resp, t);
        const json j = json::parse(t, nullptr, false);
        if (j.is_object() && j.contains("data") && j["data"].is_array() && !j["data"].empty()) b64 = j["data"][0].value("b64_json", std::string());
    } else {
        mod = modelo.empty() ? "gemini-3.1-flash-image" : modelo;
        json c = {{"contents", json::array({{{"parts", json::array({{{"text", prompt}}})}}})},
                  {"generationConfig", {{"responseModalities", json::array({"IMAGE"})}, {"imageConfig", {{"aspectRatio", aspecto(ancho, alto)}}}}}};
        const int http = curl_a_archivo(url_de(*p) + "/models/" + mod + ":generateContent", {"x-goog-api-key: " + clave, "Content-Type: application/json"},
                                        c.dump(), resp, err);
        if (http == 0) return mal(err);
        if (http != 200) return mal(error_api(resp, http));
        std::string t;
        leer_archivo(resp, t);
        const json j = json::parse(t, nullptr, false);
        if (j.is_object() && j.contains("candidates") && j["candidates"].is_array())
            for (const auto & cand : j["candidates"])
                if (cand.contains("content") && cand["content"].contains("parts"))
                    for (const auto & part : cand["content"]["parts"])
                        for (const char * k : {"inlineData", "inline_data"})
                            if (b64.empty() && part.contains(k) && part[k].is_object()) b64 = part[k].value("data", std::string());
    }
    if (b64.empty()) return mal("the API returned no image");
    const std::string datos = adjuntos::desde_base64(b64);
    const fs::path out = con_su_extension(destino(pedido, "imagen", ".png"), datos);
    if (!escribir_archivo(out, datos)) return mal("couldn't write " + ruta_txt(out));
    return {"Image created with " + std::string(p->nombre) + " (" + mod + "): " + ruta_txt(out) + " (" + tam(out) + ").", ruta_txt(out), ruta_txt(out)};
}

// ------------------------------------------------------------------ Stable Diffusion local (stable-diffusion.cpp)

// El programa (CECE_SD, o sd / sd-cli en el PATH) y el modelo (CECE_SD_MODELO, o el primero de modelos/imagen).
inline bool sd_local(std::string & prog, fs::path & modelo) {
    prog = entorno("CECE_SD");
    if (prog.empty())
        for (const char * c : {"sd-cli", "sd"})
            if (hay(c)) { prog = c; break; }
    if (prog.empty()) return false;
    const std::string m = entorno("CECE_SD_MODELO");
    if (!m.empty()) { modelo = ruta(m); return true; }
    for (const fs::path & base : carpetas_modelos()) {
        std::error_code ec;
        const fs::path dir = base / "imagen";
        if (!fs::is_directory(dir, ec)) continue;
        for (const auto & e : fs::directory_iterator(dir, ec)) {
            const std::string x = ext_de(e.path());
            if (x == ".gguf" || x == ".safetensors" || x == ".ckpt") { modelo = e.path(); return true; }
        }
    }
    return false;
}

inline Hecho imagen_sd(const std::string & prog, const fs::path & modelo, const std::string & prompt, int ancho, int alto, int pasos,
                       const fs::path & pedido) {
    fs::path out = destino(pedido, "imagen", ".png");
    if (ext_de(out) != ".png") out.replace_extension(".png");
    std::string salida;
    const int rc = correr_con_tiempo({prog, "-m", ruta_txt(modelo), "-p", prompt, "-o", ruta_txt(out), "-W", std::to_string(ancho & ~63 ? ancho & ~63 : 512),
                                      "-H", std::to_string(alto & ~63 ? alto & ~63 : 512), "--steps", std::to_string(std::clamp(pasos, 1, 150))},
                                     fs::temp_directory_path(), 1800, salida, 200000);
    std::error_code ec;
    if (rc != 0 || !fs::exists(out, ec)) return mal("Stable Diffusion failed: " + cortar(recortar(salida), 300));
    return {"Image created on your computer with Stable Diffusion (" + ruta_txt(modelo.filename()) + "): " + ruta_txt(out) + " (" + tam(out) + ").",
            ruta_txt(out), ruta_txt(out)};
}

// ------------------------------------------------------------------ voz

inline Hecho voz_api(const std::string & texto, const std::string & voz, const std::string & modelo, const fs::path & out) {
    const Proveedor * p = proveedor_buscar("openai");
    const std::string clave = p ? clave_de(*p) : std::string();
    if (clave.empty()) return mal("there's no system voice and no OpenAI key");
    const std::string e = ext_de(out);
    const std::string formato = e == ".mp3" ? "mp3" : e == ".opus" || e == ".ogg" ? "opus" : e == ".aac" ? "aac" : e == ".flac" ? "flac" : "wav";
    json c = {{"model", modelo.empty() ? "gpt-4o-mini-tts" : modelo}, {"voice", voz.empty() ? "alloy" : voz}, {"input", texto},
              {"response_format", formato}};
    std::string err;
    const int http = curl_a_archivo(url_de(*p) + "/audio/speech", {"Authorization: Bearer " + clave, "Content-Type: application/json"}, c.dump(), out, err);
    if (http == 0) return mal(err);
    if (http != 200) {
        const std::string m = error_api(out, http);
        std::error_code ec;
        fs::remove(out, ec);
        return mal(m);
    }
    return {"Audio created with OpenAI: " + ruta_txt(out) + " (" + tam(out) + ").", "", ruta_txt(out)};
}

// La voz del sistema a un WAV.  "" si fue bien; si no, por qué.
inline std::string voz_sistema(const std::string & texto, const std::string & voz, const std::string & idioma, const fs::path & wav) {
    const fs::path txt = temporal(".txt");
    if (!escribir_archivo(txt, texto)) return "couldn't write the text";
    struct Borrar {
        fs::path p;
        ~Borrar() {
            std::error_code ec;
            fs::remove(p, ec);
        }
    } borrar{txt};
    std::string out;
    std::error_code ec;
#if defined(_WIN32)
    static const char * kPs = R"PS(
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8
Add-Type -AssemblyName System.Speech
$s = New-Object System.Speech.Synthesis.SpeechSynthesizer
$vs = @($s.GetInstalledVoices() | Where-Object { $_.Enabled } | ForEach-Object { $_.VoiceInfo })
if ($vs.Count -eq 0) { Write-Output 'SIN-VOZ'; exit 3 }
$e = $null
if ($env:CECE_VOZ) { $e = $vs | Where-Object { $_.Name -like ('*' + $env:CECE_VOZ + '*') } | Select-Object -First 1 }
if (-not $e) { $e = $vs | Where-Object { $_.Culture.Name -like ($env:CECE_IDIOMA + '*') } | Select-Object -First 1 }
if ($e) { $s.SelectVoice($e.Name) }
$nombre = $s.Voice.Name
$s.SetOutputToWaveFile($env:CECE_WAV)
$s.Speak([IO.File]::ReadAllText($env:CECE_TXT, [Text.Encoding]::UTF8))
$s.Dispose()
Write-Output ('VOZ:' + $nombre)
)PS";
    poner_entorno("CECE_TXT", ruta_txt(txt));
    poner_entorno("CECE_WAV", ruta_txt(wav));
    poner_entorno("CECE_VOZ", voz);
    poner_entorno("CECE_IDIOMA", idioma);
    const fs::path f = temporal(".ps1");
    escribir_archivo(f, std::string("\xEF\xBB\xBF") + kPs);
    const int rc = correr_con_tiempo({"powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", ruta_txt(f)}, fs::temp_directory_path(), 600, out,
                                     100000);
    fs::remove(f, ec);
    if (contiene(out, "SIN-VOZ")) return "Windows has no voice installed (Settings → Time & language → Speech)";
    if (rc != 0 || !fs::exists(wav, ec)) return "the Windows voice failed: " + cortar(recortar(out), 200);
    return "";
#elif defined(__APPLE__)
    std::string v = voz;
    if (v.empty()) {  // (una voz del idioma: «say -v ?» da «Nombre   es_ES    # …»)
        std::string lista;
        correr_con_tiempo({"say", "-v", "?"}, fs::temp_directory_path(), 20, lista, 200000);
        std::istringstream in(lista);
        std::string l;
        while (std::getline(in, l)) {
            const size_t h = l.find('#');
            std::istringstream ls(l.substr(0, h));
            std::vector<std::string> ps;
            std::string w;
            while (ls >> w) ps.push_back(w);
            if (ps.size() >= 2 && minus(ps.back()).rfind(minus(idioma), 0) == 0) {
                v.clear();
                for (size_t i = 0; i + 1 < ps.size(); ++i) v += (v.empty() ? "" : " ") + ps[i];
                break;
            }
        }
    }
    const fs::path aiff = temporal(".aiff");
    std::vector<std::string> a = {"say", "-o", ruta_txt(aiff), "-f", ruta_txt(txt)};
    if (!v.empty()) a.insert(a.begin() + 1, {"-v", v});
    int rc = correr_con_tiempo(a, fs::temp_directory_path(), 600, out, 100000);
    if (rc != 0 || !fs::exists(aiff, ec)) return "say failed: " + cortar(recortar(out), 200);
    rc = correr_con_tiempo({"afconvert", "-f", "WAVE", "-d", "LEI16", ruta_txt(aiff), ruta_txt(wav)}, fs::temp_directory_path(), 120, out, 100000);
    fs::remove(aiff, ec);
    if (rc != 0 || !fs::exists(wav, ec)) return "afconvert failed: " + cortar(recortar(out), 200);
    return "";
#else
    const char * prog = hay("espeak-ng") ? "espeak-ng" : hay("espeak") ? "espeak" : nullptr;
    if (!prog) return "there's no system voice (apt install espeak-ng)";
    const std::string v = voz.empty() ? idioma : voz;
    int rc = correr_con_tiempo({prog, "-v", v, "-w", ruta_txt(wav), "-f", ruta_txt(txt)}, fs::temp_directory_path(), 600, out, 100000);
    if (rc != 0 || !fs::exists(wav, ec))  // (la voz pedida no existe: la de siempre)
        rc = correr_con_tiempo({prog, "-w", ruta_txt(wav), "-f", ruta_txt(txt)}, fs::temp_directory_path(), 600, out, 100000);
    if (rc != 0 || !fs::exists(wav, ec)) return std::string(prog) + " failed: " + cortar(recortar(out), 200);
    return "";
#endif
}

// 🔊 Voz: la del sistema (gratis, sin conexión) y, si no hay o se pide «api», la de OpenAI.
inline Hecho audio(const std::string & texto, const std::string & voz, const std::string & idioma, const std::string & motor, const std::string & modelo,
                   const fs::path & pedido) {
    if (recortar(texto).empty()) return mal("the text is missing");
    fs::path out = destino(pedido, "audio", ".wav");
    const std::string e = ext_de(out);
    if (motor == "api") return voz_api(texto, voz, modelo, out);
    const bool wav = e == ".wav";
    const fs::path w = wav ? out : temporal(".wav");
    const std::string por_que = voz_sistema(texto, voz, idioma.empty() ? "es" : idioma, w);
    if (!por_que.empty()) {
        const Proveedor * p = proveedor_buscar("openai");
        if (motor != "local" && p && !clave_de(*p).empty()) return voz_api(texto, voz, modelo, out);
        return mal(por_que);
    }
    if (!wav) {  // (a MP3, OGG, M4A… con ffmpeg; sin él, se queda en WAV)
        std::string salida;
        std::error_code ec;
        const int rc = hay("ffmpeg") ? correr_con_tiempo({"ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-i", ruta_txt(w), ruta_txt(out)},
                                                         fs::temp_directory_path(), 600, salida, 100000)
                                     : -1;
        if (rc != 0 || !fs::exists(out, ec)) {
            out.replace_extension(".wav");
            fs::rename(w, out, ec);
            if (ec) {
                fs::copy_file(w, out, fs::copy_options::overwrite_existing, ec);
                fs::remove(w, ec);
            }
            return {"Audio created with the system voice: " + ruta_txt(out) + " (" + tam(out) + "; in WAV: for " + e + " ffmpeg is needed).", "", ruta_txt(out)};
        }
        fs::remove(w, ec);
    }
    return {"Audio created with the system voice: " + ruta_txt(out) + " (" + tam(out) + ").", "", ruta_txt(out)};
}

// ------------------------------------------------------------------ la herramienta

// a: los argumentos de «generar»; ruta_de: cómo resuelve el agente las rutas (relativas a su carpeta, ~…).
inline Hecho hacer(const json & a, const std::function<fs::path(const std::string &)> & ruta_de) {
    auto txt = [&](const char * k) { return a.contains(k) && a[k].is_string() ? a[k].get<std::string>() : std::string(); };
    auto num = [&](const char * k, double d) { return a.contains(k) && a[k].is_number() ? a[k].get<double>() : d; };
    const std::string tipo = minus(txt("tipo")), motor = minus(txt("motor"));
    const fs::path pedido = txt("archivo").empty() ? fs::path() : ruta_de(txt("archivo"));
    const int ancho = std::clamp((int) num("ancho", tipo == "imagen" ? 1024 : 1280), 16, 7680);
    const int alto = std::clamp((int) num("alto", tipo == "imagen" ? 1024 : 720), 16, 4320);
    const std::string audio_in = txt("audio").empty() ? std::string() : ruta_txt(ruta_de(txt("audio")));
    if (!audio_in.empty()) {
        std::error_code ec;
        if (!fs::exists(ruta(audio_in), ec)) return mal("the audio doesn't exist: " + audio_in);
    }
    if (tipo == "imagen" || tipo == "image") {
        const std::string svg = txt("svg"), html = txt("html"), d = txt("descripcion");
        if (!svg.empty() || !html.empty() || motor == "dibujo") {
            if (svg.empty() && html.empty()) return mal("to draw, pass the drawing as svg or html");
            return dibujar(svg, html, ancho, alto, a.contains("transparente") && a["transparente"].is_boolean() && a["transparente"].get<bool>(), pedido);
        }
        if (recortar(d).empty()) return mal("the image description is missing (or draw it with svg/html)");
        std::string prog;
        fs::path modelo;
        if (motor != "api" && sd_local(prog, modelo)) return imagen_sd(prog, modelo, d, ancho, alto, (int) num("pasos", 20), pedido);
        if (motor == "local") return mal("there's no Stable Diffusion on this computer (stable-diffusion.cpp: CECE_SD and a model in modelos/imagen)");
        Hecho h = imagen_api(d, ancho, alto, txt("proveedor"), txt("modelo"), pedido);
        if (empieza(h.texto, "ERROR: there's no key"))
            h.texto = "ERROR: there's nothing to create AI images here (no local Stable Diffusion nor OpenAI/Google key). Draw it yourself with "
                      "«svg» or «html» (good for icons, logos, diagrams, charts, posters…).";
        return h;
    }
    if (tipo == "audio" || tipo == "voz") return audio(txt("texto"), txt("voz"), txt("idioma"), motor, txt("modelo"), pedido);
    if (tipo == "video" || tipo == "vídeo") {
        if (a.contains("imagenes") && a["imagenes"].is_array() && !a["imagenes"].empty()) {
            std::vector<fs::path> v;
            for (const auto & i : a["imagenes"])
                if (i.is_string()) v.push_back(ruta_de(i.get<std::string>()));
            return pase(v, num("segundos", 3), ancho, alto, audio_in, pedido);
        }
        if (txt("html").empty()) return mal("for a video, pass an html animation (CSS/JS) or a list of imagenes");
        return animacion(txt("html"), num("segundos", 5), (int) num("fps", 24), ancho, alto, audio_in, pedido);
    }
    if (tipo == "pdf") {
        if (txt("html").empty()) return mal("for a PDF, pass the document as html");
        return pdf(txt("html"), pedido);
    }
    return mal("unknown type «" + tipo + "» (imagen, audio, video or pdf)");
}

}  // namespace generar
}  // namespace cece
