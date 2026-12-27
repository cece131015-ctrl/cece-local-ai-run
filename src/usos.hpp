// usos.hpp - 🎯 Para qué vas a usar Cece: un test corto al instalarlo («cece quiz») y al abrir el panel la primera vez.
//
// Se eligen entre una y tres cosas.  Con eso se recomienda un modelo que quepa en este equipo, se deja el chat como toca y salen
// ideas para empezar.  Se guarda en config.json («uso»), en este equipo: no se manda a nadie.
// (Se incluye dentro de cece-local-ai-run.cpp, como elegir.hpp: usa su configuración, su catálogo e instalar().)
#pragma once

struct Uso {
    const char * id, * palabras;  // (cómo se puede decir al escribirlo, en inglés y en español)
    const char * icono, * nombre, * que, * consejo, * idea;
    const char * hace = "texto";  // qué hace la idea en el panel: escribirla en el chat, abrir el micrófono («voz») o ir a Integrar («integrar»)
};
static const Uso kUsos[] = {
    {"programar", " programming code coding programar programacion programación codigo código web ", "💻", "Programming", "code, web pages, games, fixing errors",
     "Open a Standard session, choose the folder of your project and tell it what to do.", "Make me a small web page with a to-do list and let me download it"},
    {"chatear", " chat chatting talk chatear charlar hablar preguntas questions ", "💬", "Chatting", "questions, ideas, learning things", "Just write. It searches the Internet by itself when it needs to.", "Explain to me how a rocket works, in simple words"},
    {"agente", " agent agente computer ordenador ", "🤖", "An agent that does things for me", "it uses the browser, your apps and your files",
     "In a Standard session, ask it to do something on the computer: it asks you before each click.", "Open the browser, look for the weather this weekend and tell me what to wear"},
    {"crear", " make making images videos files create crear hacer imagenes imágenes vídeos archivos ", "🎨", "Making images, videos and files", "pictures, videos, PDF, .zip", "Ask for it in a Standard session: it comes out in the chat, to see it and download it.", "Draw me a sunset over the mountains and give it to me as a picture"},
    {"escribir", " write writing study studying escribir estudiar estudios ", "📝", "Writing and studying", "texts, summaries, translations, homework", "Attach a document with ＋, or add your folders in Documents, and ask about them.", "Help me make a study plan for an exam in two weeks"},
    {"ver", " see understanding documents photos ver entender documentos fotos ", "👁", "Understanding images and documents", "photos, screenshots, PDF", "Paste or drag an image or a PDF into the chat and ask about it.", "Tell me what you see in the image I'm going to paste"},
    {"voz", " voice loud voz speak ", "🎤", "Talking out loud", "it listens to you and answers with its voice", "Press the microphone in the chat. The first time it downloads its ears and its voice (1.3 GB): cece voice install", "Talk to Cece", "voz"},
    {"api", " api programs programas vscode ", "🔌", "Using it in other programs", "VS Code, Claude Code, your own code…", "It has an API like OpenAI's at http://127.0.0.1:8080/v1. To connect your tools: cece integrate --auto", "Connect Cece to your tools", "integrar"},
};
constexpr size_t kMaxUsos = 3;

static const Uso * uso_de(const std::string & id) {
    for (const Uso & u : kUsos) if (id == u.id) return &u;
    return nullptr;
}
// Los elegidos (vacío: no ha elegido ninguno).  `contestado`: ya se le preguntó, aunque lo saltara.
static std::vector<std::string> usos_guardados(bool * contestado = nullptr) {
    const json c = cargar_config();
    std::vector<std::string> v;
    const bool hay = c.contains("uso") && c["uso"].is_array();
    if (contestado) *contestado = hay;
    if (hay)
        for (const auto & x : c["uso"])
            if (x.is_string() && uso_de(x.get<std::string>()) && v.size() < kMaxUsos && std::find(v.begin(), v.end(), x.get<std::string>()) == v.end()) v.push_back(x.get<std::string>());
    return v;
}
static bool guardar_usos(const std::vector<std::string> & v, std::string & err) {
    if (v.size() > kMaxUsos) { err = "choose 3 at most"; return false; }
    for (size_t i = 0; i < v.size(); ++i) {
        if (!uso_de(v[i])) { err = "I don't know «" + v[i] + "»"; return false; }
        if (std::find(v.begin(), v.begin() + (long) i, v[i]) != v.begin() + (long) i) { err = "«" + v[i] + "» is twice"; return false; }
    }
    json c = cargar_config();
    c["uso"] = v;
    guardar_config(c);
    return true;
}
static bool tiene_uso(const std::vector<std::string> & v, std::initializer_list<const char *> cuales) {
    for (const char * x : cuales) if (std::find(v.begin(), v.end(), x) != v.end()) return true;
    return false;
}
// Cómo empiezan las sesiones nuevas del panel: si hay algo que hacer en el equipo, con herramientas; si no, solo charla.
static const char * modo_de_usos(const std::vector<std::string> & v) { return v.empty() || tiene_uso(v, {"programar", "agente", "crear", "api"}) ? "estandar" : "chat"; }

struct Recomendado { std::string id, nombre, porque; };
// Un modelo del catálogo para esos usos que quepa aquí.  Vacío: este equipo es muy justo (mejor uno por API).
static Recomendado modelo_para(const std::vector<std::string> & v, const Equipo & e) {
    double vram = 0;
    for (const Gpu & g : e.gpus) if (!g.integrada) vram += (double) g.total / 1e9;
    const double ram = (double) e.ram_total / 1e9, todo = vram + ram;
    const bool codigo = tiene_uso(v, {"programar", "api"}), ojos = tiene_uso(v, {"agente", "ver", "crear"});
    Recomendado r;
    if (vram >= 20 && codigo && !ojos) r = {"qwen3.8-27b", "", "the best one for code that fits whole in your graphics card"};
    else if (todo >= 44 && ram >= 14 && ojos) r = {"qwen4-35b-a3b", "", "big, fast for its size, and it sees images"};
    else if (todo >= 30 && ram >= 14 && (codigo || !ojos)) r = {"qwen3.6-35b-a3b", "", "big and fast for its size: it shares itself out between the RAM and the graphics card"};
    else if (vram >= 11 && !codigo) r = {"gemma-4-12b", "", "it fits whole in your graphics card, and it sees images"};
    else if (vram >= 7 || ram >= 14) r = {"qwen3.5-9b", "", "a good size for this computer, and it sees images"};
    else if (vram >= 3.5 || ram >= 7) r = {"qwen3.5-4b", "", "small, so that it runs well here, and it sees images"};
    if (r.id.empty()) return r;
    const json cat = cargar_catalogo();
    for (const auto & m : cat["modelos"]) if (m.value("id", "") == r.id) r.nombre = m.value("nombre", r.id);
    if (r.nombre.empty()) r.nombre = r.id;
    return r;
}
static bool modelo_instalado(const std::string & id) {
    std::error_code ec;
    const json cat = cargar_catalogo();
    for (const auto & m : cat["modelos"])
        if ((id.empty() || m.value("id", "") == id) && m.contains("instalado") && fs::exists(ruta(m["instalado"].value("archivo", "")), ec)) return true;
    return id.empty() && !modelos_sueltos(cat).empty();
}

// Lo que se escribe («1 3 4», «1,3», «programming agent») → los usos.  false: no se entiende, o son más de tres.
static bool leer_usos(const std::string & texto, std::vector<std::string> & v, std::string & err) {
    v.clear();
    std::string t = minus(texto);
    for (char & c : t) if (c == ',' || c == ';' || c == '+' || c == '.' || c == '\t') c = ' ';
    const size_t cuantos = sizeof kUsos / sizeof *kUsos;
    for (std::string x : partir(t, ' ')) {
        if ((x = recortar(x)).empty() || x == "and" || x == "y") continue;
        const Uso * u = nullptr;
        if (x.find_first_not_of("0123456789") == std::string::npos) {
            const int n = x.size() < 4 ? std::atoi(x.c_str()) : 0;
            if (n >= 1 && n <= (int) cuantos) u = &kUsos[n - 1];
        } else for (const Uso & y : kUsos) if (!u && contiene(y.palabras, " " + x + " ")) u = &y;
        if (!u) { err = "I don't understand «" + x + "»: type the numbers, like 1 3 4"; return false; }
        if (std::find(v.begin(), v.end(), u->id) == v.end()) v.push_back(u->id);
    }
    if (v.size() > kMaxUsos) { err = "You chose " + std::to_string(v.size()) + ": 3 at most. Keep the ones you'll use the most"; return false; }
    return true;
}

static bool terminal_de_verdad() {
#if defined(_WIN32)
    return _isatty(_fileno(stdin)) != 0 && _isatty(_fileno(stdout)) != 0;
#else
    return isatty(0) != 0 && isatty(1) != 0;
#endif
}

// 🎯 cece quiz.  Primero pregunta (sin esperar a mirar el equipo): false si no hay que seguir.
//   --primera: lo lanza el instalador.  Solo pregunta si nunca se ha contestado y hay alguien delante.
static bool preguntar_usos(const Args & a, std::vector<std::string> & v) {
    bool contestado = false;
    const std::vector<std::string> antes = usos_guardados(&contestado);
    if (a.tiene("--primera") && (contestado || !terminal_de_verdad())) return false;
    std::string err;
    std::string dicho;
    for (const auto & x : a.sueltos) dicho += x + " ";
    if (!recortar(dicho).empty()) {  // «cece quiz 1 3»
        if (!leer_usos(dicho, v, err)) { std::printf("%s✗ %s.%s\n", ROJO, err.c_str(), RESET); return false; }
        if (!v.empty()) return guardar_usos(v, err);
    }
    std::printf("\n%s🎯 What are you going to use Cece for?%s  %sChoose up to 3: with that I recommend you a model and leave everything ready.%s\n\n", NEGRITA, RESET, TENUE, RESET);
    int n = 0;
    for (const Uso & u : kUsos) {
        const bool ya = std::find(antes.begin(), antes.end(), u.id) != antes.end();
        std::printf("  %s%d%s  %s %s%s%s  %s%s%s\n", CIAN, ++n, RESET, u.icono, NEGRITA, u.nombre, RESET, TENUE, u.que, ya ? " · chosen now" : "");
        std::printf("%s", RESET);
    }
    std::printf("\n   %sIt stays on this computer. To change it: cece quiz%s\n", TENUE, RESET);
    for (int veces = 0; veces < 5; ++veces) {
        std::printf("\n   Your numbers, like %s1 3 4%s (Enter: %s): ", CIAN, RESET, antes.empty() ? "skip it" : "leave it as it is");
        std::fflush(stdout);
        std::string r;
        if (!leer_linea(r)) { std::printf("\n"); return false; }
        if (recortar(r).empty()) {
            if (!contestado) guardar_usos({}, err);  // (no se vuelve a preguntar solo)
            std::printf("   %sAll right. Whenever you want: cece quiz%s\n", TENUE, RESET);
            return false;
        }
        if (leer_usos(r, v, err) && !v.empty()) return guardar_usos(v, err);
        std::printf("   %s✗ %s.%s\n", ROJO, err.empty() ? "Choose at least one" : err.c_str(), RESET);
        err.clear();
    }
    return false;
}

// …y con el equipo ya mirado, lo que sale de ahí.
static int contar_usos(const std::vector<std::string> & v, const Args & a, const Equipo & e) {
    std::string cuales;
    for (const auto & x : v) cuales += (cuales.empty() ? "" : " · ") + std::string(uso_de(x)->icono) + " " + uso_de(x)->nombre;
    std::printf("\n%s✓ %s%s\n", VERDE, cuales.c_str(), RESET);
    for (const auto & x : v) std::printf("   %s %s\n", uso_de(x)->icono, uso_de(x)->consejo);
    if (tiene_uso(v, {"crear"}) && !equipo::hay_programa("ffmpeg")) std::printf("   %s⚠ %s%s\n", AMARILLO, generar::falta_ffmpeg().c_str(), RESET);
    const Recomendado r = modelo_para(v, e);
    if (r.id.empty()) {
        std::printf("\n   This computer is very short of memory for a local model. With a key (some are free) you can use one by API: %scece keys%s\n", CIAN, RESET);
        return 0;
    }
    std::printf("\n   🧠 For you: %s%s%s, %s.\n", NEGRITA, r.nombre.c_str(), RESET, r.porque.c_str());
    if (modelo_instalado(r.id)) { std::printf("   %s✓ You already have it.%s  Open it: %scece chat %s%s\n", VERDE, RESET, CIAN, r.id.c_str(), RESET); return 0; }
    if (modelo_instalado("") || !(terminal_de_verdad() || a.tiene("--si"))) {
        std::printf("   To install it: %scece install %s%s\n", CIAN, r.id.c_str(), RESET);
        return 0;
    }
    // (instalar() dice cuánto pesa y pregunta antes de bajar nada)
    if (!instalar(r.id, a, e).ok) std::printf("   Whenever you want: %scece install %s%s\n", CIAN, r.id.c_str(), RESET);
    else std::printf("   Now: %scece app%s (its window) or %scece chat%s\n", CIAN, RESET, CIAN, RESET);
    return 0;
}

// Lo mismo, para el panel.
static json usos_json(const Equipo & e) {
    bool contestado = false;
    const std::vector<std::string> v = usos_guardados(&contestado);
    json j = {{"preguntar", !contestado}, {"max", kMaxUsos}, {"elegidas", v}, {"modo", modo_de_usos(v)}, {"opciones", json::array()}, {"modelo", nullptr}};
    for (const Uso & u : kUsos) j["opciones"].push_back({{"id", u.id}, {"icono", u.icono}, {"nombre", u.nombre}, {"que", u.que}, {"consejo", u.consejo}, {"idea", u.idea}, {"hace", u.hace}});
    if (v.empty()) return j;
    if (const Recomendado r = modelo_para(v, e); !r.id.empty()) j["modelo"] = {{"id", r.id}, {"nombre", r.nombre}, {"porque", r.porque}, {"instalado", modelo_instalado(r.id)}};
    if (tiene_uso(v, {"crear"}) && !equipo::hay_programa("ffmpeg")) j["aviso"] = generar::falta_ffmpeg();
    return j;
}
