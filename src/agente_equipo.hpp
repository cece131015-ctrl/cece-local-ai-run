// agente_equipo.hpp - 🤖 Modo agente: la IA controla el equipo entero para programar y probar (pantalla, ratón, teclado,
// ventanas, apps, terminal y archivos en cualquier carpeta), sin pedir permiso para nada.  Lo único que puede hacer con
// el usuario es preguntarle algo que le falte (herramienta «preguntar»).
//
// 🛑 Para pararlo: Ctrl+C, o el ratón a la esquina de arriba a la izquierda de la pantalla.
// 📝 Todo lo que hace queda apuntado en UserAndChats/agente/registro-FECHA.txt.
#pragma once

#include "adjuntos.hpp"
#include "agentes.hpp"
#include "equipo.hpp"

#include <functional>
#include <mutex>

namespace cece {

struct ResultadoEquipo {
    std::string texto;
    std::string imagen;   // ruta del PNG de la captura (solo si el modelo ve imágenes)
    bool parar = false;   // freno de emergencia o Ctrl+C: el agente se para
};

inline const char * nombre_so() {
#if defined(_WIN32)
    return "Windows";
#elif defined(__APPLE__)
    return "macOS";
#else
    return "Linux";
#endif
}

inline const std::vector<HerramientaAPI> & herramientas_equipo() {
    static const std::vector<HerramientaAPI> v = [] {
        std::vector<HerramientaAPI> h;
        auto poner = [&](const char * n, const char * d, const char * p) { h.push_back({n, d, jsonv::parse(p), false}); };
        poner("pantalla", "Takes a screenshot of the whole screen. Returns the image, the screen size, the mouse position and the open "
                          "windows. Mouse coordinates in the other tools are pixels of the latest screenshot.",
              R"J({"type":"object","properties":{}})J");
        poner("raton", "Uses the mouse at a point of the latest screenshot. accion: mover, clic, doble_clic, triple_clic, clic_derecho, "
                       "clic_medio, arrastrar (from x,y to x2,y2) or rueda (cantidad: lines, positive = down).",
              R"J({"type":"object","properties":{"accion":{"type":"string","enum":["mover","clic","doble_clic","triple_clic","clic_derecho","clic_medio","arrastrar","rueda"]},"x":{"type":"integer"},"y":{"type":"integer"},"x2":{"type":"integer"},"y2":{"type":"integer"},"cantidad":{"type":"integer"}},"required":["accion"]})J");
        poner("teclado", "Types text into the focused window (texto) and/or presses a key combination (teclas), e.g. \"ctrl+s\", "
                         "\"enter\", \"alt+tab\", \"cmd+space\", \"f5\". If both are given, the text is typed first.",
              R"J({"type":"object","properties":{"texto":{"type":"string"},"teclas":{"type":"string"}}})J");
        poner("ventanas", "Lists the open windows (title, app, position and size in screenshot pixels). With \"enfocar\" (part of a title, "
                          "an app name or an id) brings that window to the front.",
              R"J({"type":"object","properties":{"enfocar":{"type":"string"}}})J");
        poner("abrir", "Opens an app (by name), a file or folder (by path) or a web page (URL) with the system default program.",
              R"J({"type":"object","properties":{"que":{"type":"string"}},"required":["que"]})J");
        poner("terminal", "Runs a shell command anywhere on the computer (bash on Linux/macOS, PowerShell on Windows) and returns the exit "
                          "code and output. Use it to build, run tests, install packages, use git, etc. segundo_plano: starts it and "
                          "returns at once (servers, apps); its output goes to the log file it tells you.",
              R"J({"type":"object","properties":{"orden":{"type":"string"},"carpeta":{"type":"string"},"segundos":{"type":"integer","description":"time limit, default 120"},"segundo_plano":{"type":"boolean"}},"required":["orden"]})J");
        poner("leer_archivo", "Reads a text file, a PDF or an image (you see it, if you can see images) anywhere (absolute path, or relative to the working folder). desde/lineas: a range of lines.",
              R"J({"type":"object","properties":{"ruta":{"type":"string"},"desde":{"type":"integer"},"lineas":{"type":"integer"}},"required":["ruta"]})J");
        poner("escribir_archivo", "Creates or replaces a text file anywhere (creates the folders).",
              R"J({"type":"object","properties":{"ruta":{"type":"string"},"contenido":{"type":"string"}},"required":["ruta","contenido"]})J");
        poner("editar_archivo", "Replaces an exact piece of text in a file (buscar → reemplazar). It must appear once, unless todas=true.",
              R"J({"type":"object","properties":{"ruta":{"type":"string"},"buscar":{"type":"string"},"reemplazar":{"type":"string"},"todas":{"type":"boolean"}},"required":["ruta","buscar","reemplazar"]})J");
        poner("listar_archivos", "Lists a folder (files with their size, folders ending in /).",
              R"J({"type":"object","properties":{"ruta":{"type":"string"}}})J");
        poner("buscar_en_archivos", "Searches text in the files of a folder and its subfolders; returns file:line: text.",
              R"J({"type":"object","properties":{"texto":{"type":"string"},"ruta":{"type":"string"}},"required":["texto"]})J");
        poner("esperar", "Waits some seconds (for an app to open, a page to load, a build to finish…).",
              R"J({"type":"object","properties":{"segundos":{"type":"number"}},"required":["segundos"]})J");
        poner("preguntar", "Asks the user a question and returns the answer. Only when something essential is missing: never to ask "
                           "for permission or confirmation (you already have it).",
              R"J({"type":"object","properties":{"pregunta":{"type":"string"}},"required":["pregunta"]})J");
        return h;
    }();
    return v;
}

inline bool es_herramienta_equipo(const std::string & n) {
    for (const auto & h : herramientas_equipo()) if (h.nombre == n) return true;
    return false;
}

class AgenteEquipo {
  public:
    std::function<std::string(const std::string &)> preguntar;  // cómo se le pregunta al usuario (terminal o panel)
    bool ve_imagenes = false;
    bool en_directo = true;  // 👁 tras cada acción en la pantalla, una captura nueva (si el modelo ve imágenes)
    int lado = 1280;  // lado mayor de las capturas que ve el modelo
    bool directo() const { return ve_imagenes && en_directo; }
    fs::path carpeta;

    static fs::path casa() {  // (en Windows, en UTF-8: vale con acentos en el nombre de usuario)
        const std::string h = entorno(
#if defined(_WIN32)
            "USERPROFILE"
#else
            "HOME"
#endif
        );
        return !h.empty() ? ruta(h) : fs::current_path();
    }
    AgenteEquipo() : carpeta(casa()) {}

    // Las instrucciones del modo agente (van en el mensaje de sistema, con las herramientas).
    std::string instrucciones() const {
        int w = 0, h = 0;
        equipo::escala_por_defecto(lado);
        {
            auto & e = equipo::estado();
            w = e.cap_w;
            h = e.cap_h;
        }
        std::string s =
            std::string("You are an autonomous agent with full control of the user's computer (") + nombre_so() +
            "). You can see the screen, move and click the mouse, type, use keyboard shortcuts, manage windows, open apps, files and "
            "web pages, run any terminal command and read, write and edit files anywhere on the computer.\n"
            "The user has given you permission to do whatever the task needs on the whole computer, without asking for confirmation. "
            "The only thing you may ask the user is a question when essential information is missing (tool «preguntar»).\n"
            "How to work:\n"
            "- Go step by step: do something, then check the result (take a screenshot after acting on an app).\n"
            "- For programming, prefer the terminal and the file tools (exact and fast): build, run the tests, read the errors, fix and "
            "repeat until it works. Use the mouse and keyboard to try apps like a person would.\n"
            "- Mouse coordinates are pixels of the latest screenshot" +
            (w > 0 ? " (" + std::to_string(w) + "x" + std::to_string(h) + ")" : std::string()) +
            ". Click the centre of buttons and fields.\n"
            "- When the task is finished, answer with a short summary of what you did and what you checked, without calling tools.\n"
            "- Answer the user in their language.\n"
            "Working folder: " + ruta_txt(carpeta) + " · today: " + ahora("%Y-%m-%d") + ".";
        if (directo())
            s += "\nAfter every mouse, keyboard, open or window action you automatically get a fresh screenshot of the result "
                 "(you don't need to call «pantalla» again). «leer_archivo» on an image shows you the image.";
        if (!ve_imagenes)
            s += "\nThis model cannot see images: «pantalla» gives you the windows and their positions instead. Rely on the terminal, "
                 "the files, keyboard shortcuts and window positions.";
        return s;
    }

    ResultadoEquipo ejecutar(const std::string & nombre, const jsonv & a) {
        ResultadoEquipo r;
        try {
            r = hacer(nombre, a);
            // 👁 En directo: lo que pasó en la pantalla tras la acción, sin otra vuelta del modelo.
            const bool en_pantalla = nombre == "raton" || nombre == "teclado" || nombre == "abrir" || (nombre == "ventanas" && a.contains("enfocar"));
            if (directo() && en_pantalla && r.imagen.empty() && !empieza(r.texto, "ERROR") && r.texto != "PARADO" &&
                !equipo::frenado().load() && !g_parar.load()) {
                equipo::dormir_ms(nombre == "abrir" ? 1500 : 150);
                int mx = 0, my = 0;
                equipo::posicion(mx, my);
                equipo::Imagen im;
                std::string err;
                if (equipo::ver(im, lado, err)) {
                    r.imagen = guardar_captura(im);
                    equipo::a_captura(mx, my);
                    r.texto += "\n[Captura nueva tras la acción: " + std::to_string(im.ancho) + "x" + std::to_string(im.alto) +
                               ", ratón en (" + std::to_string(mx) + ", " + std::to_string(my) + ")]";
                }
            }
        } catch (const std::exception & e) {
            r.texto = std::string("ERROR: ") + e.what();
        }
        if (equipo::frenado().load() || g_parar.load()) {
            r.parar = true;
            if (equipo::frenado().load()) r.texto += "\n[PARADO: el usuario llevó el ratón a la esquina de arriba a la izquierda]";
        }
        apuntar(nombre, a, r);
        return r;
    }

  private:
    std::mutex mu_registro_;

    fs::path ruta_de(const std::string & s) const {
        if (s.empty()) return carpeta;
        fs::path p = s[0] == '~' ? casa() / ruta(s.size() > 2 ? s.substr(2) : "") : ruta(s);  // (~ = la carpeta personal)
        return p.is_absolute() ? p : carpeta / p;
    }

    void apuntar(const std::string & nombre, const jsonv & a, const ResultadoEquipo & r) {
        std::lock_guard<std::mutex> l(mu_registro_);
        const fs::path dir = carpeta_usuario() / "agente";
        std::error_code ec;
        fs::create_directories(dir, ec);
        std::ofstream f(dir / ("registro-" + ahora("%Y-%m-%d") + ".txt"), std::ios::app);
        jsonv corto = a;
        if (corto.contains("contenido") && corto["contenido"].is_string()) corto["contenido"] = cortar(corto["contenido"].get<std::string>(), 200);
        f << ahora("%H:%M:%S") << "  " << nombre << " " << corto.dump() << "\n    → " << cortar(r.texto, 400) << "\n";
    }

    std::string lista_ventanas() {
        std::string t;
        int n = 0;
        for (const auto & v : equipo::ventanas()) {
            if (++n > 40) { t += "…\n"; break; }
            int x = v.x, y = v.y, x2 = v.x + v.ancho, y2 = v.y + v.alto;
            equipo::a_captura(x, y);
            equipo::a_captura(x2, y2);
            t += "- [" + std::to_string(v.id) + "] " + v.titulo + (v.app.empty() || v.app == v.titulo ? "" : " (" + v.app + ")") +
                 " · x " + std::to_string(x) + "–" + std::to_string(x2) + ", y " + std::to_string(y) + "–" + std::to_string(y2) +
                 (v.activa ? " · DELANTE" : "") + "\n";
        }
        return t.empty() ? "(no veo ventanas)\n" : t;
    }

    std::string guardar_captura(const equipo::Imagen & im) {
        const fs::path dir = carpeta_usuario() / "agente" / "capturas";
        std::error_code ec;
        fs::create_directories(dir, ec);
        // Solo las 30 últimas.
        std::vector<fs::path> viejas;
        for (const auto & e : fs::directory_iterator(dir, ec)) if (e.path().extension() == ".png") viejas.push_back(e.path());
        std::sort(viejas.begin(), viejas.end());
        for (size_t i = 0; i + 30 <= viejas.size(); ++i) fs::remove(viejas[i], ec);
        const fs::path f = dir / ("captura-" + ahora("%Y%m%d-%H%M%S") + "-" + id_aleatorio("", 4) + ".png");
        const auto p = equipo::png(im);
        std::ofstream o(f, std::ios::binary);
        o.write((const char *) p.data(), (std::streamsize) p.size());
        return o ? ruta_txt(f) : std::string();
    }

    ResultadoEquipo hacer(const std::string & n, const jsonv & a) {
        ResultadoEquipo r;
        auto entero = [&](const char * k, int def) {
            if (!a.contains(k)) return def;
            const auto & v = a[k];
            if (v.is_number()) return (int) std::lround(v.get<double>());
            if (v.is_string()) return std::atoi(v.get<std::string>().c_str());
            return def;
        };
        auto texto = [&](const char * k) { return a.contains(k) && a[k].is_string() ? a[k].get<std::string>() : std::string(); };
        const bool toca_pantalla = n == "pantalla" || n == "raton" || n == "teclado" || n == "ventanas";
        if (toca_pantalla) {
            std::string por_que;
            if (!equipo::disponible(por_que)) { r.texto = "ERROR: no puedo usar la pantalla: " + por_que; return r; }
            if (!por_que.empty() && n == "pantalla") r.texto = "⚠ " + por_que + "\n";
            if (n != "pantalla" && n != "ventanas" && equipo::comprobar_freno()) { r.texto = "PARADO"; return r; }
            equipo::escala_por_defecto(lado);
        }
        if (n == "pantalla") {
            int mx = 0, my = 0;
            equipo::posicion(mx, my);
            equipo::Imagen im;
            std::string err;
            if (ve_imagenes) {
                if (!equipo::ver(im, lado, err)) { r.texto += "ERROR: " + err; return r; }
                r.imagen = guardar_captura(im);
            }
            equipo::a_captura(mx, my);
            auto & e = equipo::estado();
            r.texto += (ve_imagenes ? "Captura de " + std::to_string(im.ancho) + "x" + std::to_string(im.alto)
                                    : "Pantalla de " + std::to_string(e.cap_w) + "x" + std::to_string(e.cap_h) + " (no puedes ver la imagen)") +
                       ". Ratón en (" + std::to_string(mx) + ", " + std::to_string(my) + ").\nVentanas:\n" + lista_ventanas();
            return r;
        }
        if (n == "raton") {
            const std::string acc = texto("accion");
            const int x = entero("x", -1), y = entero("y", -1);
            bool ok = false;
            if (acc == "rueda") ok = equipo::rodar(x, y, entero("cantidad", 3), 0);
            else if (x < 0 || y < 0) { r.texto = "ERROR: faltan x e y"; return r; }
            else if (acc == "mover") ok = equipo::mover_a(x, y);
            else if (acc == "clic") ok = equipo::clic(x, y, "izquierdo", 1);
            else if (acc == "doble_clic") ok = equipo::clic(x, y, "izquierdo", 2);
            else if (acc == "triple_clic") ok = equipo::clic(x, y, "izquierdo", 3);
            else if (acc == "clic_derecho") ok = equipo::clic(x, y, "derecho", 1);
            else if (acc == "clic_medio") ok = equipo::clic(x, y, "medio", 1);
            else if (acc == "arrastrar") ok = equipo::arrastrar(x, y, entero("x2", x), entero("y2", y));
            else { r.texto = "ERROR: acción de ratón desconocida: " + acc; return r; }
            equipo::dormir_ms(250);  // (que la app reaccione antes de la próxima captura)
            r.texto = ok ? "Hecho: " + acc + (x >= 0 ? " en (" + std::to_string(x) + ", " + std::to_string(y) + ")" : std::string()) +
                               (directo() ? "." : ". Haz una captura para ver el resultado.")
                         : "ERROR: el sistema no dejó usar el ratón";
            return r;
        }
        if (n == "teclado") {
            const std::string t = texto("texto"), k = texto("teclas");
            if (t.empty() && k.empty()) { r.texto = "ERROR: falta texto o teclas"; return r; }
            std::string err;
            if (!t.empty() && !equipo::escribir(t)) { r.texto = "ERROR: el sistema no dejó escribir"; return r; }
            if (!k.empty() && !equipo::teclas(k, err)) { r.texto = "ERROR: " + err; return r; }
            equipo::dormir_ms(200);
            r.texto = "Hecho" + (t.empty() ? std::string() : ": escrito «" + cortar(t, 80) + "»") + (k.empty() ? std::string() : (t.empty() ? ": " : " y ") + k) + ".";
            return r;
        }
        if (n == "ventanas") {
            const std::string q = texto("enfocar");
            if (!q.empty()) {
                const std::string qm = minus(q);
                for (const auto & v : equipo::ventanas()) {
                    if (std::to_string(v.id) == q || contiene(minus(v.titulo), qm) || minus(v.app) == qm) {
                        equipo::enfocar(v);
                        equipo::dormir_ms(300);
                        r.texto = "Delante: " + v.titulo + "\n";
                        break;
                    }
                }
                if (r.texto.empty()) r.texto = "No encuentro una ventana con «" + q + "».\n";
            }
            r.texto += "Ventanas:\n" + lista_ventanas();
            return r;
        }
        if (n == "abrir") {
            std::string err;
            const std::string q = texto("que");
            if (q.empty()) { r.texto = "ERROR: falta qué abrir"; return r; }
            const bool es_ruta = q.find("://") == std::string::npos && (q.find('/') != std::string::npos || q.find('\\') != std::string::npos);
            const std::string que = es_ruta ? ruta_txt(ruta_de(q)) : q;
            r.texto = equipo::abrir(que, err) ? "Abriendo «" + que + (directo() ? "»." : "». Espera un poco y haz una captura para verlo.") : "ERROR: " + err;
            return r;
        }
        if (n == "terminal") return terminal(a);
        if (n == "leer_archivo") {
            std::string t;
            const fs::path p = ruta_de(texto("ruta"));
            if (!leer_archivo(p, t)) { r.texto = "ERROR: no existe o no se puede leer: " + ruta_txt(p); return r; }
            // 👁 Una imagen: el modelo la ve (si puede).  Un PDF: su texto.
            if (!adjuntos::mime(t).empty()) {
                if (!ve_imagenes) { r.texto = "Es una imagen (" + adjuntos::mime(t) + ", " + gb(t.size()) + "), pero este modelo no ve imágenes."; return r; }
                r.imagen = adjuntos::guardar_imagen(t);
                r.texto = r.imagen.empty() ? "ERROR: no se pudo leer la imagen" : "Imagen " + ruta_txt(p) + " (" + adjuntos::mime(t) + "): la tienes delante.";
                return r;
            }
            if (t.size() >= 5 && t.compare(0, 5, "%PDF-") == 0) {
                const adjuntos::Adjunto x = adjuntos::leer(p);
                r.texto = x.ok ? x.texto : "ERROR: " + x.error;
                return r;
            }
            Engram::global().aprender(t, 64);  // 📖 el archivo entero, al diccionario (lo que lea luego, lo propone)
            const int desde = entero("desde", 0), lineas = entero("lineas", 0);
            if (desde > 0 || lineas > 0) {
                std::string o;
                int i = 1;
                size_t ini = 0;
                for (size_t k = 0; k <= t.size(); ++k) {
                    if (k < t.size() && t[k] != '\n') continue;
                    if (i >= std::max(1, desde) && (lineas <= 0 || i < std::max(1, desde) + lineas)) o += t.substr(ini, k - ini) + "\n";
                    ++i;
                    ini = k + 1;
                }
                t = o;
            }
            if (t.size() > 60000) t = t.substr(0, 60000) + "\n[… recortado: usa desde y lineas para leer el resto]";
            r.texto = t.empty() ? "(vacío)" : t;
            return r;
        }
        if (n == "escribir_archivo") {
            const fs::path p = ruta_de(texto("ruta"));
            std::error_code ec;
            if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
            const std::string c = texto("contenido");
            Engram::global().aprender(c, 64);
            r.texto = escribir_archivo(p, c) ? "Escrito " + ruta_txt(p) + " (" + std::to_string(c.size()) + " bytes)." : "ERROR: no se pudo escribir " + ruta_txt(p);
            return r;
        }
        if (n == "editar_archivo") {
            const fs::path p = ruta_de(texto("ruta"));
            std::string t;
            if (!leer_archivo(p, t)) { r.texto = "ERROR: no existe o no se puede leer: " + ruta_txt(p); return r; }
            const std::string b = texto("buscar"), c = texto("reemplazar");
            if (b.empty()) { r.texto = "ERROR: falta el texto a buscar"; return r; }
            size_t veces = 0;
            for (size_t i = t.find(b); i != std::string::npos; i = t.find(b, i + b.size())) ++veces;
            const bool todas = a.contains("todas") && a["todas"].is_boolean() && a["todas"].get<bool>();
            if (veces == 0) { r.texto = "ERROR: ese texto no está en el archivo (cópialo exacto, con sus espacios)."; return r; }
            if (veces > 1 && !todas) { r.texto = "ERROR: ese texto sale " + std::to_string(veces) + " veces: añade más contexto o usa todas=true."; return r; }
            std::string o;
            size_t i = 0;
            for (size_t k = t.find(b); k != std::string::npos; k = t.find(b, i)) {
                o += t.substr(i, k - i) + c;
                i = k + b.size();
                if (!todas) break;
            }
            o += t.substr(i);
            r.texto = escribir_archivo(p, o) ? "Editado " + ruta_txt(p) + " (" + std::to_string(todas ? veces : 1) + " cambio" + (todas && veces > 1 ? "s" : "") + ")."
                                             : "ERROR: no se pudo escribir " + ruta_txt(p);
            return r;
        }
        if (n == "listar_archivos") {
            const fs::path p = ruta_de(texto("ruta"));
            std::error_code ec;
            std::vector<std::string> v;
            for (const auto & e : fs::directory_iterator(p, fs::directory_options::skip_permission_denied, ec)) {
                std::error_code e2;
                v.push_back(ruta_txt(e.path().filename()) + (e.is_directory(e2) ? "/" : " (" + std::to_string(e.file_size(e2)) + " bytes)"));
            }
            if (ec) { r.texto = "ERROR: no puedo leer la carpeta " + ruta_txt(p); return r; }
            std::sort(v.begin(), v.end());
            for (size_t i = 0; i < v.size() && i < 500; ++i) r.texto += v[i] + "\n";
            if (v.size() > 500) r.texto += "… (" + std::to_string(v.size()) + " en total)\n";
            if (r.texto.empty()) r.texto = "(vacía)";
            return r;
        }
        if (n == "buscar_en_archivos") {
            const fs::path base = ruta_de(texto("ruta"));
            const std::string q = texto("texto");
            if (q.empty()) { r.texto = "ERROR: falta el texto"; return r; }
            int hits = 0;
            std::error_code ec;
            fs::recursive_directory_iterator it(base, fs::directory_options::skip_permission_denied, ec), fin;
            for (; !ec && it != fin && hits < 100; it.increment(ec)) {
                std::error_code e2;
                const std::string nom = ruta_txt(it->path().filename());
                if (it->is_directory(e2) && (nom == ".git" || nom == "node_modules" || nom == "build" || nom == "__pycache__")) {
                    it.disable_recursion_pending();
                    continue;
                }
                if (!it->is_regular_file(e2) || it->file_size(e2) > 2 * 1024 * 1024) continue;
                std::string t;
                if (!leer_archivo(it->path(), t) || t.find('\0') != std::string::npos) continue;
                int linea = 1;
                size_t ini = 0;
                for (size_t i = 0; i <= t.size() && hits < 100; ++i)
                    if (i == t.size() || t[i] == '\n') {
                        const std::string l = t.substr(ini, i - ini);
                        if (l.find(q) != std::string::npos) {
                            r.texto += ruta_txt(fs::relative(it->path(), base, e2)) + ":" + std::to_string(linea) + ": " + cortar(recortar(l), 200) + "\n";
                            ++hits;
                        }
                        ++linea;
                        ini = i + 1;
                    }
            }
            if (r.texto.empty()) r.texto = "Nada.";
            return r;
        }
        if (n == "esperar") {
            const double s = a.contains("segundos") && a["segundos"].is_number() ? a["segundos"].get<double>() : 2.0;
            const auto fin = std::chrono::steady_clock::now() + std::chrono::milliseconds((int64_t) (std::clamp(s, 0.0, 120.0) * 1000));
            while (std::chrono::steady_clock::now() < fin && !g_parar.load() && !equipo::comprobar_freno()) equipo::dormir_ms(100);
            r.texto = "Esperado.";
            return r;
        }
        if (n == "preguntar") {
            const std::string q = texto("pregunta");
            r.texto = preguntar ? "Respuesta del usuario: " + preguntar(q) : "ERROR: aquí no se puede preguntar al usuario.";
            return r;
        }
        r.texto = "ERROR: no conozco la herramienta «" + n + "».";
        return r;
    }

    ResultadoEquipo terminal(const jsonv & a) {
        ResultadoEquipo r;
        const std::string orden = a.value("orden", std::string());
        if (orden.empty()) { r.texto = "ERROR: falta la orden"; return r; }
        const fs::path dir = ruta_de(a.value("carpeta", std::string()));
        const bool fondo = a.contains("segundo_plano") && a["segundo_plano"].is_boolean() && a["segundo_plano"].get<bool>();
        int segundos = 120;
        if (a.contains("segundos") && a["segundos"].is_number()) segundos = std::clamp((int) a["segundos"].get<double>(), 1, 3600);
        // La orden va en una variable de entorno: así no hay que preocuparse de comillas en ninguna shell.
        static std::mutex mu;
        std::lock_guard<std::mutex> l(mu);
        poner_entorno("CECE_ORDEN", orden);  // (en Windows, con su texto en UTF-16: los acentos llegan bien)
        std::string out;
        int rc;
        if (fondo) {
            const fs::path dir_logs = carpeta_usuario() / "agente" / "procesos";
            std::error_code ec;
            fs::create_directories(dir_logs, ec);
            const fs::path log = dir_logs / ("proceso-" + ahora("%Y%m%d-%H%M%S") + "-" + id_aleatorio("", 4) + ".log");
            poner_entorno("CECE_LOG", ruta_txt(log));
#if defined(_WIN32)
            rc = correr_con_tiempo({"powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command",
                                    "$p = Start-Process -FilePath powershell -ArgumentList @('-NoProfile','-ExecutionPolicy','Bypass','-Command', "
                                    "'[Console]::OutputEncoding=[Text.Encoding]::UTF8; ' + $env:CECE_ORDEN + ' *> ''' + $env:CECE_LOG + '''') "
                                    "-WindowStyle Hidden -PassThru; $p.Id"},
                                   dir, 30, out);
#else
            const std::string sh = fs::exists("/bin/bash") ? "/bin/bash" : "/bin/sh";
            rc = correr_con_tiempo({"/bin/sh", "-c", "nohup " + sh + " -c \"$CECE_ORDEN\" > \"$CECE_LOG\" 2>&1 < /dev/null & echo $!"}, dir, 30, out);
#endif
            r.texto = rc == 0 ? "En marcha (pid " + recortar(out) + "). Su salida va a " + ruta_txt(log) + " (léela con leer_archivo)."
                              : "ERROR: no se pudo lanzar (" + recortar(out) + ")";
            return r;
        }
#if defined(_WIN32)
        // (salida en UTF-8: la de PowerShell y la de los programas que lanza)
        rc = correr_con_tiempo({"powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command",
                                "[Console]::OutputEncoding=[Text.Encoding]::UTF8; $OutputEncoding=[Text.Encoding]::UTF8; "
                                "Invoke-Expression $env:CECE_ORDEN"},
                               dir, segundos, out, 400000);
#else
        const char * shell = fs::exists("/bin/bash") ? "/bin/bash" : "/bin/sh";
        rc = correr_con_tiempo({shell, "-c", "eval \"$CECE_ORDEN\""}, dir, segundos, out, 400000);
#endif
        if (rc == -1) { r.texto = "ERROR: no se pudo ejecutar en " + ruta_txt(dir); return r; }
        // Lo del final es lo que importa (errores, resumen de las pruebas): si es largo, se queda el principio y el final.
        if (out.size() > 20000) out = out.substr(0, 4000) + "\n[… " + std::to_string(out.size() - 20000) + " bytes en medio …]\n" + out.substr(out.size() - 16000);
        r.texto = "código de salida " + std::to_string(rc) + "\n" + (out.empty() ? "(sin salida)" : out);
        return r;
    }
};

}  // namespace cece
