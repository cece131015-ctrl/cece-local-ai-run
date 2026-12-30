// cece-local-ai-run - motor de IA local de Cece.
//
// Inferencia con llama.cpp y reparto de memoria para correr modelos enormes con poca RAM y VRAM:
//   🍳 GPU = cocinero · 🧑‍🍳 RAM = ayudante · 🏃 CPU = pasaplatos · 🥫 SSD = despensa
// Guarda los chats, instala modelos de Hugging Face y, si un modelo no está en el catálogo, lo busca, lo añade,
// lee su GGUF y deduce qué necesita.  Windows, macOS y Linux, en la terminal.
#include "catalogo.hpp"
#include "chats.hpp"
#include "titulos.hpp"
#include "notas.hpp"
#include "gguf_info.hpp"
#include "hardware.hpp"
#include "memoria.hpp"
#include "perfiles.hpp"
#include "plugins.hpp"
#include "repos_poner.hpp"
#include "motor.hpp"
#include "motor_cece.hpp"
#include "motor_externo.hpp"
#include "motor_remoto.hpp"
#include "motor_ik.hpp"
#include "motor_magnitude.hpp"
#include "motor_fast.hpp"
#include "compactar.hpp"
#include "continuar.hpp"
#include "internet.hpp"
#include "controladores.hpp"
#include "discos.hpp"
#include "enlaces.hpp"
#include "plan.hpp"
#include "util.hpp"
#include "al_dia.hpp"
#include "agente_equipo.hpp"
#include "optimizar.hpp"

#include "llama.h"

#include <map>
#include <set>
#include <sstream>

using namespace cece;

#ifndef CECE_LLAMA_TAG
#define CECE_LLAMA_TAG "?"
#endif

// ================================================================== Plan de lectura del prompt ==================================================================
// Plan de lectura del prompt: trozos iguales en la rejilla de 256 tokens (menos trozos = menos pasadas) y reparto de los expertos
// de RAM entre la CPU y el puente de la gráfica.  Es el mismo código de nucleo/src/cocina/prefill/, aquí dentro del archivo.
namespace cece::prefill {

/// The rows of the last card's output a split read can hold for the draft layer before the kept last chunk: the last
/// two chunks handed on stay in the two hand-off buffers they came in, and earlier ones go past `chunk` rows in either
/// buffer of `hand_rows` rows, which no chunk writes.  `chunks`: the part's chunk sizes, the kept last one included.
inline int64_t split_draft_room(const std::vector<int64_t>& chunks, int64_t chunk, int64_t hand_rows) {
    int64_t room = 2 * std::max<int64_t>(0, hand_rows - chunk);
    for (size_t i = chunks.size() >= 3 ? chunks.size() - 3 : 0; i + 1 < chunks.size(); ++i) room += chunks[i];
    return room;
}

/// `tokens` up on the 256-token grid, at most `cap`.
inline int64_t grid_chunk(int64_t tokens, int64_t cap) {
    if (tokens <= 0 || cap <= 0) return 0;
    return std::min(cap, (tokens + 255) / 256 * 256);
}

/// How one card reads a part of `tokens` in chunks of at most `cap`: equal chunks on the 256-token grid for the fewest
/// chunks, and with `head_ok` a long part starts with a chunk of `head_chunk`.  The chunk, and the head chunk (0: none;
/// never one the chunk does not exceed, as the prompt path reads no first chunk longer than the rest).
inline std::pair<int64_t, int64_t> one_card_chunks(int64_t tokens, int64_t cap, bool head_ok, int64_t head_chunk) {
    int64_t want = grid_chunk(tokens, cap);
    if (want > 0 && tokens > cap) {
        const int64_t parts = (tokens + cap - 1) / cap;
        want = grid_chunk((tokens + parts - 1) / parts, cap);
    }
    int64_t head = 0;
    if (head_ok && tokens > cap && tokens >= 2 * head_chunk && cap > head_chunk) {
        const int64_t rem = tokens - head_chunk, parts = (rem + cap - 1) / cap;
        want = grid_chunk((rem + parts - 1) / parts, cap);
        head = head_chunk;
    }
    if (head >= want) head = 0;
    return {want, head};
}

/// The sizes of the chunks the prompt path reads a part of `tokens` in, for a chunk and head chunk: a first chunk of
/// min(head, chunk) when the part is longer than one chunk, then chunks of `chunk`, the last one what is left.
inline std::vector<int64_t> chunk_list(int64_t tokens, int64_t chunk, int64_t head) {
    std::vector<int64_t> v;
    const int64_t first = tokens > chunk && head > 0 ? std::min(head, chunk) : chunk;
    for (int64_t at = 0; chunk > 0 && at < tokens;) {
        const int64_t T = std::min(at == 0 ? first : chunk, tokens - at);
        v.push_back(T);
        at += T;
    }
    return v;
}

}  // namespace cece::prefill

namespace cece::prefill {

/// The prices of the split, fixed for a run (no timing during a request, so the same request takes the same split every
/// run). Both sides read the same pinned memory: each rate is the one measured with the other side running.
struct CpuBusRates {
    double cpu_bytes_per_ms = 0;    ///< the CPU pool's reads of expert weights
    double cpu_ms_per_row = 0;      ///< the CPU's work per (token, expert) row beyond the read
    double card_bytes_per_ms = 0;   ///< the main card's staging of experts from RAM and their products
};

/// Of `n` RAM experts of `blob` bytes each, how many the CPU takes: it takes candidates in the order of `cand_rows` (their
/// rows, the fewest first), as many as make the longer of its time and the card's time for the rest the shortest. 0 when a
/// rate is missing.
inline int cpu_take(const CpuBusRates& r, double blob, int n, const std::vector<int>& cand_rows) {
    if (r.cpu_bytes_per_ms <= 0 || r.card_bytes_per_ms <= 0 || n <= 0) return 0;
    const double cpu_exp = blob / r.cpu_bytes_per_ms, card_exp = blob / r.card_bytes_per_ms;
    int best = 0;
    double best_t = n * card_exp, cpu_t = 0;
    const int m = std::min<int>((int) cand_rows.size(), n);
    for (int k = 1; k <= m; ++k) {
        cpu_t += cpu_exp + cand_rows[(size_t) k - 1] * r.cpu_ms_per_row;
        const double t = std::max(cpu_t, (n - k) * card_exp);
        if (t < best_t) {
            best_t = t;
            best = k;
        }
    }
    return best;
}

}  // namespace cece::prefill
// ==================================================================================================================================================

static const char * kVersion = "6.11.0";
static bool g_verbose = false;

// ------------------------------------------------------------------ argumentos
struct Args {
    std::string orden;
    std::vector<std::string> sueltos;
    std::map<std::string, std::string> v;
    bool tiene(const std::string & k) const { return v.count(k) != 0; }
    std::string str(const std::string & k, const std::string & d = "") const {
        auto it = v.find(k);
        return it == v.end() ? d : it->second;
    }
    double num(const std::string & k, double d) const {
        auto it = v.find(k);
        return it == v.end() ? d : std::atof(it->second.c_str());
    }
};

// 🎯 --precision estricta: la memoria K/V en 16 bits como en llama.cpp de serie (nunca en 8) y solo atajos que no cambian
// ni un número (la especulativa da el mismo texto con y sin ella).  Ya no cambia el motor: sigue leyendo ik_llama.cpp y
// escribiendo el propio.  El mismo texto exacto que llama.cpp (el propio suma los decimales en otro orden y, con modelos
// comprimidos, alguna vez elige otro token cuando dos empatan) solo con --motor llama.
// 🧩 El driver del núcleo de la NVIDIA en Linux: "nvdriver" (nvidia_rs), "nvidia" o "" (ninguno cargado).
[[maybe_unused]] static std::string driver_nvidia() {
#if defined(__linux__)
    std::error_code ec;
    if (fs::exists("/sys/module/nvidia_rs", ec)) return "nvdriver";
    if (fs::exists("/sys/module/nvidia", ec)) return "nvidia";
#endif
    return "";
}

static bool precision_estricta(const Args & a) { return minus(a.str("--precision", "normal")) == "estricta"; }

// 🇬🇧 English names for commands, options and values (the Spanish ones keep working: they are what cece uses inside).
static const std::map<std::string, std::string> & alias_ordenes() {
    static const std::map<std::string, std::string> m = {
        {"serve", "servir"}, {"integrate", "integrar"}, {"integrations", "integrar"}, {"api-keys", "claves-api"}, {"access-keys", "claves-api"},
        {"tunnel", "tunel"}, {"túnel", "tunel"}, {"tunnels", "tunel"}, {"keys", "claves"}, {"voice", "voz"}, {"install", "instalar"}, {"search", "buscar"}, {"models", "modelos"}, {"computer", "equipo"},
        {"hardware", "equipo"}, {"gpus", "graficas"}, {"drivers", "controladores"}, {"use", "usar"}, {"uninstall", "desinstalar"},
        {"remove", "desinstalar"}, {"profile", "perfil"}, {"profiles", "perfiles"}, {"settings", "config"}, {"complete", "completar"}, {"completion", "completar"},
        {"compress", "comprimir"}, {"quantize", "comprimir"}, {"update", "actualizar"}, {"analyze", "analizar"}, {"dictionary", "diccionario"},
        {"help", "ayuda"}, {"quiz", "cuestionario"}, {"test", "cuestionario"}, {"agent", "agente"}, {"optimize", "optimizar"}, {"disk", "disco"}, {"disks", "disco"}, {"discos", "disco"}, {"drive", "disco"},
        {"drives", "disco"}, {"grafica", "gpu"}, {"gráfica", "gpu"}, {"card", "gpu"}, {"cards", "gpu"}, {"graphics", "gpu"}};
    return m;
}
static const std::map<std::string, std::string> & alias_opciones() {
    static const std::map<std::string, std::string> m = {
        {"--engine", "--motor"}, {"--reader", "--leer"}, {"--port", "--puerto"}, {"--key", "--clave"}, {"--parallel", "--paralelo"},
        {"--open", "--abrir"}, {"--sounds", "--sonidos"}, {"--write", "--escribir"}, {"--yes", "--si"}, {"-y", "--si"}, {"--continue", "--continuar"},
        {"--context", "--contexto"}, {"--system", "--sistema"}, {"--think", "--pensar"}, {"--no-think", "--sin-pensar"},
        {"--no-thinking", "--sin-pensar"}, {"--quant", "--cuant"}, {"--choose", "--elegir"}, {"--no-color", "--sin-color"},
        {"--threads", "--hilos"}, {"--think-cloud", "--pensar-nube"}, {"--connections", "--conexiones"}, {"--mode", "--modo"}, {"--no-check", "--sin-revisar"}, {"--no-memory", "--sin-memoria"},
        {"--no-plugins", "--sin-plugins"}, {"--no-speculative", "--sin-especulativa"}, {"--speculative", "--especulativa"},
        {"--draft", "--borrador"}, {"--no-vision", "--sin-vision"}, {"--no-engram", "--sin-engram"}, {"--no-phone", "--sin-movil"},
        {"--phone-port", "--movil-puerto"}, {"--library", "--biblioteca"}, {"--no-predictor", "--sin-adivino"},
        {"--extra-experts", "--adivino-extra"}, {"--gpu-experts", "--expertos-gpu"}, {"--ram-experts", "--expertos-ram"},
        {"--no-profile", "--sin-perfil"}, {"--no-mtp", "--sin-mtp"}, {"--no-dflash", "--sin-dflash"}, {"--measure", "--medir"}, {"--all", "--todos"},
        {"--reorder", "--reordenar"}, {"--action", "--accion"}, {"--repetitive", "--repetitivo"}, {"--batch", "--lote"},
        {"--hardware-profile", "--equipo"}, {"--vram-margin", "--margen-vram"}, {"--load", "--carga"}, {"--input", "--entrada"},
        {"--output", "--salida"}, {"--model", "--modelo"}, {"--provider", "--proveedor"}, {"--external-dir", "--externo-dir"},
        {"--external-config", "--externo-config"}, {"--keep", "--conservar"}, {"--redo", "--rehacer"}, {"--permisos", "--permissions"}, {"--no-optimize", "--sin-optimizar"}, {"--close", "--cerrar"}, {"--help", "--ayuda"},
        {"--disk", "--disco"}, {"--drive", "--disco"}, {"--gpus", "--gpu"}, {"--graphics", "--gpu"}, {"--gigant", "--magnitude"}, {"--no-hands", "--sin-manos"}, {"--no-notes", "--sin-notas"}};
    return m;
}
// Values in English → the internal ones.
static std::string valor_en_espanol(const std::string & op, const std::string & v) {
    const std::string x = minus(v);
    static const std::map<std::string, std::string> pensar = {{"low", "bajo"}, {"medium", "medio"}, {"high", "alto"}, {"custom", "personalizado"}};
    if ((op == "--pensar" || op == "--pensar-nube") && pensar.count(x)) return pensar.at(x);
    if (op == "--precision" && x == "strict") return "estricta";
    if (op == "--modo" && x == "agent") return "agente";
    if (op == "--motor" && (x == "mixed")) return "mixto";
    if (op == "--motor" && (x == "external")) return "externo";
    if (op == "--motor" && (x == "own" || x == "cece-only")) return "cece";
    if (op == "--motor" && (x == "magnitude-only" || x == "gigant-only" || x == "gigant-solo")) return "magnitude-solo";
    if (op == "--motor" && (x == "gigant" || x == "cece-gigant" || x == "giant")) return "magnitude";
    if (op == "--motor" && (x == "fast" || x == "fast-motor" || x == "gigant-fast-motor" || x == "lmx" || contiene(x, "maxxer"))) return "gigant-fast";
    if (op == "--leer" && x == "own") return "cece";
    if (x == "always" && op == "--vision") return "siempre";
    if (x == "notify" && op == "--actualizar") return "avisar";
    if (x == "yes" && (op == "--vision" || op == "--especulativa")) return "si";
    return v;
}

static Args leer_args(const std::vector<std::string> & a) {
    static const char * banderas[] = {"--si", "--verbose", "--sin-color", "--sin-pensar", "--cpu", "--kv-f16", "--elegir",
                                      "--ayuda", "-h", "--help", "--version", "--medir", "--sin-especulativa",
                                      "--repetitivo", "--sin-mtp", "--sin-dflash", "--sin-adivino", "--sin-revisar", "--sin-perfil", "--sin-memoria", "--sin-plugins", "--todos",
                                      "--reordenar", "--abrir", "--escribir", "--accion", "--sin-vision", "--sin-engram", "--sin-movil",
                                      "--auto", "--control", "--rehacer", "--conservar", "--sin-optimizar", "--sin-manos", "--sin-notas", "--progreso", "--sonidos", "--primera"};
    Args r;
    for (size_t i = 1; i < a.size(); ++i) {
        std::string x = a[i];
        if (empieza(x, "--") || x == "-h" || x == "-y") {
            const size_t eq = x.find('=');
            std::string op = eq == std::string::npos ? x : x.substr(0, eq);
            if (auto it = alias_opciones().find(op); it != alias_opciones().end()) op = it->second;
            if (eq != std::string::npos) { r.v[op] = valor_en_espanol(op, x.substr(eq + 1)); continue; }
            bool bandera = false;
            for (const char * b : banderas) bandera |= op == b;
            if (bandera || i + 1 >= a.size()) r.v[op] = "1";
            else r.v[op] = valor_en_espanol(op, a[++i]);
        } else if (r.orden.empty()) {
            r.orden = minus(x);
            if (auto it = alias_ordenes().find(r.orden); it != alias_ordenes().end()) r.orden = it->second;
        } else {
            r.sueltos.push_back(x);
        }
    }
    // Sub-commands in English.
    if (!r.sueltos.empty()) {
        static const std::map<std::string, std::string> sub = {
            {"program", "programa"}, {"all", "todo"}, {"set", "poner"}, {"remove", "quitar"}, {"test", "probar"}, {"new", "nuevo"},
            {"list", "lista"}, {"models", "modelos"}, {"status", "estado"}, {"learn", "aprender"}, {"clear", "borrar"}, {"search", "buscar"},
            {"install", "instalar"}, {"update", "actualizar"}, {"allow", "permitir"}};
        const std::string s0 = minus(r.sueltos[0]);
        const bool con_sub = r.orden == "actualizar" || r.orden == "claves" || r.orden == "plugins" || r.orden == "plugin" ||
                             r.orden == "engram" || r.orden == "diccionario";
        if (con_sub && sub.count(s0)) r.sueltos[0] = sub.at(s0);
    }
    return r;
}

static const PerfilEquipo * g_perfil = nullptr;  // --equipo ID

static void ayuda() {
    std::printf(
        "%s👨‍🍳 cece-local-ai-run %s%s · own engine (nucleo) + Cece Gigant Model Motor + ik_llama.cpp · llama.cpp %s as backup\n\n"
        "  %sserve%s [model] [--port 8080] [--key X] [--parallel N] [--open]   🌐 local AI environment: web panel, OpenAI- and\n"
        "        Anthropic-compatible API (VS Code, OpenCode, Codex, Claude Code…), agents, documents, monitor and the phone.  Panel: http://127.0.0.1:8080\n"
        "  app                         🪟 Cece in its own window: the panel without a browser, the engine started for you\n"
        "  %sintegrate%s [claude-code|codex|opencode|vscode|aider] [--write] [--auto]   adds cece to those tools as an extra option\n"
        "  voice [install|say TEXT|listen FILE]        🎤 talk to the AI: its ears and its voice, in this computer\n"
        "  tunnel home|internet [--server USER@HOST]   🌍 Cece from the devices at home, or from anywhere by SSH, with a key\n"
        "  mcp                         🔌 cece's plugins for any program that takes MCP servers (stdio)\n"
        "  api-keys [list|create NAME|revoke ID]   🔑 keys for other programs (your network, your phone) to use cece's API\n"
        "  %schat%s [model] [--continue N|last] [--context 65536] [--system \"...\"] [--think LEVEL]\n"
        "        Chat in the terminal. Chats are saved automatically.\n"
        "  chat openai:gpt-5.5 · anthropic:claude-sonnet-5-5 · google:gemini-3.1-pro-preview · kimi:kimi-k3 · deepseek:deepseek-v4-pro\n"
        "        ☁️  Models by API key, with the same --think levels.  Keys: keys [set|remove|test|models|model] PROVIDER\n"
        "  %smodels%s                       the catalog (✓ = installed)\n"
        "  %sinstall%s <model>              from the catalog, hf:user/repo[:QUANT] or your own .gguf\n"
        "  install gguf: <link>         🔗 the page of any model on Hugging Face: it finds its GGUF and the version for this computer\n"
        "        If the model isn't in the catalog, it's searched on Hugging Face and added.\n"
        "        Options: --quant Q4_K_M · --choose (you pick the repo) · --yes (don't ask)\n"
        "  %sanalyze%s <model|file.gguf>    reads the GGUF, says what it needs and how it would split it\n"
        "  %ssearch%s <text>                searches GGUF models on Hugging Face\n"
        "  %schats%s [delete N]             your saved chats\n"
        "  %scomputer%s                     GPUs, RAM and CPU the engine sees\n"
        "  %sgpu%s [0|1|both|NAME|auto|none]   🎮 which graphics card the AI uses: one, the other or both (every engine, Cece Gigant Model Motor too)\n"
        "  %sdisk%s [D:|auto] [--measure]    💽 which disk the AI runs from · disk move <model> D: moves a model to it\n"
        "  gpus                          checks the graphics cards and offers the recommended driver for AI\n"
        "  %sbench%s [model] [--prompt 512] [--gen 128] [--rep 3] [--repetitive]   measures real tok/s\n"
        "  bench [model] --a-la-vez 1,2,4,8   🚦 scaling: tok/s with several chats at once (own engine)\n"
        "  %sagent%s [model]   🤖 the AI controls your computer (screen, mouse, keyboard, apps, terminal) to code and test\n"
        "  engram [learn PATH | search TEXT | clear]   📖 a dictionary of your things (chats, code, documents) for every model\n"
        "  dflash [model]                ⚡ downloads the DFlash-2 drafter of an installed model: same text, written faster\n"
        "  %supdate%s [--all]               updates the catalog; --all adds every DeepSeek, Qwen and Kimi with GGUF\n"
        "  update program                updates cece-local-ai-run (engine, app and panel) and its tools (Git, CMake, Vulkan…)\n"
        "  quiz [1 3 4]                  🎯 what you'll use Cece for (3 at most): it recommends a model and leaves it ready\n"
        "  settings [key value]          default settings (context, engine, reader, think…) · also: config\n"
        "  complete powershell|bash      Tab completion\n"
        "  %suse%s <model>                  default model · %suninstall%s <model>\n"
        "  %scompress%s <model> [Q4_K_M]    quantizes a BF16/F16/F32 model to fewer bits (Q8_0, Q6_K, Q5_K_M, Q4_K_M, IQ4_XS, Q3_K_M…)\n"
        "        The original stays (--borrar-original removes it) and the compressed one is installed.\n"
        "  %splugins%s                      AI tools in any language: plugins new <name> [--lenguajes python,javascript]\n"
        "        · plugins test <tool> [texto=hola | '{json}'] · plugins lenguajes · plugins carpeta · plugins restaurar\n\n"
        "  GPUs: --backend cuda|nvdriver|vulkan|metal|rocm|sycl|cpu · --gpu 0|1|both|NAME · --cpu (no GPU) · computer --measure\n"
        "  Disk: --disk D: (this time) · to keep it: disk D:\n"
        "  Engine: --engine auto|mixed|cece|ik|gigant|gigant-only|gigant-fast|llama|external\n"
        "         auto: the best for each model · mixed (or cece): ik_llama.cpp reads the prompt and the own engine writes ·\n"
        "         ik: ik_llama.cpp reads and writes · gigant: the three engines (Cece Gigant Model Motor for what doesn't fit in the graphics\n"
        "         card, mixed for what fits) · gigant-only: Cece Gigant Model Motor alone · gigant-fast: Cece Gigant Model Fast Motor and\n"
        "         nothing else, the fastest with big MoE models (the others use it too when it suits the model) · llama: llama.cpp, the backup · --temp 0.7 · --max 4096 · --threads N\n"
        "         --reader ik|cece|auto  who reads the prompt for the own engine (ik: ik_llama.cpp, the default; cece: the own\n"
        "         engine; auto: the faster on this computer)\n"
        "         --mode chat|agent  💬 chat (default) · 🤖 agent: the AI controls your whole computer (screen, mouse, keyboard,\n"
        "         windows, apps, terminal and files) to code and test, without asking (it only asks questions).\n"
        "         To stop it: Ctrl+C or move the mouse to the top-left corner.  --carpeta DIR: where it works\n"
        "  Precision: --precision normal|strict  (strict: K/V memory in 16 bits; the exact same text as llama.cpp only with --engine llama)\n"
        "  %sprofile%s [16-32|5090-128]  reference computers: which model, which quantization and how many tok/s to expect\n"
        "        --hardware-profile ID  limits VRAM/RAM to that profile and picks its model and quantization (chat, bench, analyze)\n"
        "  Own engine: --ram-expertos GB (expert cache in RAM) · --vram GB · --no-predictor\n"
        "              --gpu-experts N · --ram-experts N (experts per layer on the GPU / in RAM; unset: half and half)\n"
        "              --extra-experts N · --no-profile (don't remember the most used experts) · --no-check (graphics cards)\n"
        "  llama.cpp: --kv auto|q8|f16 · --vram-margin 0.6 · --verbose\n"
        "  Speed: --speculative auto|mtp|ngram|no (or --no-speculative) · --draft N · --batch N (prompt) · --load auto|mmap|ram|dio\n"
        "  Reasoning: --think low = 1024 tokens · medium = 4096 · high = 12000 (default) · extra = 20000 · max = 56000\n"
        "           · N = that many tokens · no · xmax = no limit + thinks deeply + reviews before answering (context 32768)\n"
        "           · custom --input N --output N: tokens to read (prompt and history) and to write (reasoning + answer)\n"
        "  The Spanish names of commands and options still work (servir, instalar, --motor, --pensar…).\n"
        "  Data in %s (change it with CECE_HOME):\n"
        "     Modelos/       every model (also the .gguf files you drop there)  · on another disk: cece disk\n"
        "     UserAndChats/  chats, memories and user data                     · CECE_USUARIO\n",
        NEGRITA, kVersion, RESET, CECE_LLAMA_TAG, CIAN, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET, CIAN,
        RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET,
        ruta_txt(carpeta_datos()).c_str());
}

// 🇬🇧 The chat commands in English (/new, /open…) → the internal Spanish ones.
static std::string orden_chat(const std::string & texto) {
    static const std::map<std::string, std::string> m = {
        {"/new", "/nuevo"}, {"/open", "/abrir"}, {"/delete", "/borrar"}, {"/system", "/sistema"}, {"/think", "/pensar"},
        {"/quit", "/salir"}, {"/image", "/imagen"}, {"/file", "/archivo"}, {"/video", "/archivo"}, {"/vídeo", "/archivo"}, {"/screen", "/pantalla"}, {"/live", "/directo"},
        {"/attachments", "/adjuntos"}, {"/remember", "/recordar"}, {"/memory", "/memoria"}, {"/forget", "/olvidar"},
        {"/compact", "/compactar"}, {"/help", "/ayuda"}};
    const std::string c = minus(texto.substr(0, texto.find(' ')));
    const auto it = m.find(c);
    return it == m.end() ? c : it->second;
}

static bool es_orden_chat(const std::string & texto) {
    static const std::set<std::string> v = {"/abrir", "/adjuntos", "/archivo", "/ayuda", "/borrar", "/captura", "/chats", "/cocina", "/compactar", "/directo", "/exit", "/help", "/imagen", "/img", "/memoria", "/nuevo", "/olvidar", "/pantalla", "/pensar", "/plan", "/plugins", "/q", "/recordar", "/salir", "/sistema", "/skills", "/temp"};
    return v.count(orden_chat(texto)) > 0;
}

static bool preguntar(const std::string & q, const Args & a) {
    if (a.tiene("--si")) return true;
    std::printf("%s [S/n] ", q.c_str());
    std::fflush(stdout);
    std::string r;
    if (!leer_linea(r)) return false;
    r = minus(recortar(r));
    return r.empty() || r == "s" || r == "si" || r == "sí" || r == "y" || r == "yes";
}

// ------------------------------------------------------------------ configuración
static json cargar_config() {
    std::string t;
    if (leer_archivo(carpeta_usuario() / "config.json", t)) {
        try { return json::parse(t); } catch (...) {}
    }
    return json::object();
}
static void guardar_config(const json & c) { escribir_archivo(carpeta_usuario() / "config.json", c.dump(2)); }

static bool resolver_modelo(const std::string & nombre_in, fs::path & archivo, std::string & id, bool & existe_en_catalogo);
static double bits_de_tipo(const std::string & t_in);
static int cmd_completar(const Args & a);
static int actualizar_programa(const Args & a);
static bool lanzar_actualizacion(std::string & err);
static int cmd_gpu(const Args & a, Equipo & e);
static int cmd_disco(const Args & a);
static Args g_args_escritos;  // lo que se escribió en la orden, sin los ajustes guardados (el panel los cambia con Cece abierto)

// ⚙️ Ajustes por defecto (orden «config»): lo que se pondría en cada orden con --clave valor, guardado una vez.
// Lo que se escriba en la orden manda sobre lo guardado.
struct Ajuste {
    const char * clave;
    const char * bandera;  // la opción que equivale (--sin-x: el ajuste es «si/no» y «no» la pone)
    const char * valores;  // "num", "texto", "si/no" o una lista "a|b|c"
    const char * ayuda;
};
static const Ajuste kAjustes[] = {
    {"motor", "--motor", "auto|externo|cece|mixto|ik|magnitude|magnitude-solo|gigant-fast|llama", "engine (mixto or cece: ik_llama.cpp reads and the own engine writes; ik: ik_llama.cpp reads and writes everything; gigant: the three, Cece Gigant Model Motor for what doesn't fit in the graphics card and mixed for what fits; gigant-only: Cece Gigant Model Motor alone; gigant-fast: Cece Gigant Model Fast Motor and nothing else; llama: llama.cpp, the backup)"},
    {"adelantar", "--adelantar", "auto|no", "⚡ in the panel, the model opens as soon as you start typing, not when you press Enter"},
    {"recordar-leido", "--recordar-leido", "auto|no", "📌 Cece Gigant Model Fast Motor keeps on the disk what it has already read (the instructions, and your last chats): it answers at once instead of reading them again. Up to about 5 GB; deleting a chat deletes its part"},
    {"fast-motor", "--fast-motor", "auto|no", "🏁 the other engine modes use Cece Gigant Model Fast Motor by themselves for MoE models that don't fit whole in a dedicated graphics card, while it is the fastest here; no: never"},
    {"magnitude", "--magnitude", "auto|no", "🌋 Cece Gigant Model Motor by itself for what doesn't fit in GPU + RAM, Engram models and those the own engine can't run; no: never"},
    {"engram", "--sin-engram", "si/no", "📖 Engram dictionary: learns from your chats, code and documents and suggests text to any model"},
    {"leer", "--leer", "ik|cece|auto", "who reads the prompt for the own engine (ik: ik_llama.cpp, the default)"},
    {"modo", "--modo", "chat|agente", "chat: talk; agente: the AI controls the whole computer to code and test"},
    {"permissions", "--permissions", "ask|free|admin", "🔐 what the agent may do on the computer: ask = it asks you before each action; free = it acts without asking, without administrator (default); admin = it acts without asking, as administrator (the system asks you once, at start)"},
    {"manos", "--sin-manos", "si/no", "🖐 normal sessions can use the browser and the apps of this computer (asking first, unless you give them full access)"},
    {"actualizar", "--actualizar", "auto|avisar|no", "🔄 new versions of Cece and its engines: auto installs them by itself in the background, without closing anything (Windows; elsewhere it tells you); avisar: it only tells you; no: it doesn't look"},
    {"notas", "--sin-notas", "si/no", "🧠 the AI notes down by itself what's worth remembering about you (you see and delete it in Memory)"},
    {"conexiones", "--conexiones", "num", "⚡ connections at once when downloading a model (1-16; default 6: big files download much faster)"},
    {"optimizar", "--sin-optimizar", "si/no", "🧹 at start, idle programs give back the RAM they don't need (Windows; nothing is closed)"},
    {"cerrar", "--cerrar", "texto", "🧹 programs to close when Cece starts, as with the X: discord,chrome (none by default)"},
    {"vision", "--vision", "auto|si|siempre|no", "👁 auto: the own engine writes (it can't see yet) and the other engines see; si: models with mmproj always see (another engine runs them, slower)"},
    {"internet", "--internet", "auto|no", "🌐 the chat searches the web, opens pages and looks at images by itself when it needs to"},
    {"buscador", "--buscador", "texto", "🌐 search engine: auto (your browser, in DuckDuckGo) or the address of your own SearXNG (https://…)"},
    {"precision", "--precision", "normal|estricta", "estricta: K/V memory in 16 bits (the exact same text as llama.cpp: engine llama)"},
    {"contexto", "--contexto", "num", "chat context tokens (default: 65536, or less if the memory is short)"},
    {"pensar", "--pensar", "no|bajo|medio|alto|extra|max|xmax|personalizado", "how much it reasons before answering"},
    {"pensar-nube", "--pensar-nube", "auto|no|bajo|medio|alto|extra|max|xmax", "☁️ how much the models by API reason when you don't choose it (auto: just enough, so that they answer soon)"},
    {"entrada", "--entrada", "num", "custom thinking: tokens to read (prompt and history)"},
    {"salida", "--salida", "num", "custom thinking: tokens to write (reasoning + answer)"},
    {"temp", "--temp", "num", "temperature (0 = always the most likely)"},
    {"max", "--max", "num", "max tokens per answer (0 = no limit)"},
    {"hilos", "--hilos", "num", "CPU threads (0 = all)"},
    {"sistema", "--sistema", "texto", "system message for new chats"},
    {"adivino", "--sin-adivino", "si/no", "expert predictor (MoE models)"},
    {"adivino-extra", "--adivino-extra", "num", "extra fixed experts per token (the predictor already adds the doubtful ones)"},
    {"expertos-gpu", "--expertos-gpu", "num", "experts per layer on the GPU"},
    {"expertos-ram", "--expertos-ram", "num", "experts per layer in RAM"},
    {"ram-expertos", "--ram-expertos", "num", "GB of RAM for the expert cache"},
    {"vram", "--vram", "num", "GB of VRAM it may use"},
    {"gpu", "--gpu", "texto", "🎮 graphics cards to use, by number or name: 0 · 1 · 0,1 · all · auto · none (see them and choose: cece gpu)"},
    {"disco", "--disco", "texto", "💽 disk (or folder) where the models live, and every engine runs them from: D: · a folder · auto (see them and choose: cece disk)"},
    {"cpu", "--cpu", "si/no", "CPU only (no graphics card)"},
    {"backend", "--backend", "texto", "cuda, vulkan, nvdriver (Linux), rocm, sycl, metal or cpu"},
    {"movil", "--sin-movil", "si/no", "📱 the phone over Wi-Fi (panel → 📱 Phone)"},
    {"movil-puerto", "--movil-puerto", "num", "phone port (8090)"},
    {"biblioteca", "--biblioteca", "texto", "folder of the phone library (movies, series, music…)"},
    {"kv", "--kv", "auto|q8|f16", "llama.cpp K/V memory"},
    {"especulativa", "--especulativa", "auto|mtp|ngram|no", "speculative writing"},
    {"dflash", "--sin-dflash", "si/no", "⚡ download each model's DFlash-2 drafter by itself (it guesses the next words and the model checks them: same text, written faster)"},
    {"borrador", "--borrador", "num", "tokens the speculative draft proposes"},
    {"lote", "--lote", "num", "tokens per chunk when reading the prompt (0 = automatic)"},
    {"carga", "--carga", "auto|mmap|ram|dio", "how the model is loaded"},
    {"plugins", "--sin-plugins", "si/no", "tools (plugins) in the chat"},
    {"memoria", "--sin-memoria", "si/no", "memories across chats"},
    {"perfil", "--sin-perfil", "si/no", "remember each model's most used experts"},
    {"revisar", "--sin-revisar", "si/no", "check the graphics cards at start"},
    {"color", "--sin-color", "si/no", "colors in the terminal"},
    {"equipo", "--equipo", "texto", "reference hardware profile (see: profile)"},
    {"servir-puerto", "--puerto", "num", "🌐 serve: port (8080)"},
    {"servir-host", "--host", "texto", "🌐 serve: address (127.0.0.1; 0.0.0.0 for the network, needs an API key)"},
    {"servir-clave", "--clave", "texto", "🌐 serve: key the clients must send"},
    {"servir-paralelo", "--paralelo", "num", "🌐 serve: chats at once with the own engine (continuous batching)"},
    {"servir-modelos", "--modelos-a-la-vez", "num", "🌐 serve: local models loaded at once"},
    {"servir-cola", "--cola", "num", "🌐 serve: requests waiting per model before answering «busy» (32)"},
};
// 🌋 Por dentro el motor se sigue llamando «magnitude»; en lo que se lee, «gigant».
static std::string valores_a_la_vista(std::string v) {
    for (const auto & [de, a] : {std::pair<std::string, std::string>{"magnitude-solo", "gigant-only"}, {"magnitude", "gigant"}})
        for (size_t p = 0; (p = v.find(de, p)) != std::string::npos; p += a.size()) v.replace(p, de.size(), a);
    return v;
}
static const Ajuste * buscar_ajuste(const std::string & c_in) {
    std::string c = c_in;
    while (!c.empty() && c.back() == ':') c.pop_back();  // («config censure: no» también vale)
    if (c == "permisos" || c == "permission") c = "permissions";
    if (c == "optimize") c = "optimizar";
    if (c == "update" || c == "updates") c = "actualizar";
    if (c == "get-ready") c = "adelantar";
    if (c == "keep-read" || c == "remember-read") c = "recordar-leido";
    if (c == "hands") c = "manos";
    if (c == "notes") c = "notas";
    if (c == "connections" || c == "connection") c = "conexiones";
    if (c == "think-cloud" || c == "think-api") c = "pensar-nube";
    if (c == "think") c = "pensar";
    if (c == "gigant" || c == "cece-gigant") c = "magnitude";
    if (c == "engine") c = "motor";
    if (c == "close") c = "cerrar";
    if (c == "disk" || c == "drive" || c == "discos") c = "disco";
    if (c == "gpus" || c == "grafica" || c == "gráfica" || c == "graficas" || c == "gráficas" || c == "graphics" || c == "card") c = "gpu";
    for (const Ajuste & x : kAjustes) if (c == x.clave) return &x;
    return nullptr;
}
static bool es_si(const std::string & v) { return v == "si" || v == "sí" || v == "yes" || v == "true" || v == "1" || v == "on"; }
static bool es_no(const std::string & v) { return v == "no" || v == "false" || v == "0" || v == "off"; }

// Comprueba y normaliza un valor; devuelve "" si no vale (y explica por qué en `err`).
static std::string valor_ajuste(const Ajuste & x, const std::string & v_in, std::string & err) {
    const std::string v = recortar(x.valores == std::string("texto") ? v_in : minus(v_in));
    const std::string tipo = x.valores;
    if (v.empty()) { err = "the value is missing"; return ""; }
    if (tipo == "num") {
        char * fin = nullptr;
        const double n = std::strtod(v.c_str(), &fin);
        if (!fin || *fin) { err = "has to be a number"; return ""; }
        if (x.clave == std::string("conexiones") && (n < 1 || n > 16)) { err = "has to be from 1 to 16"; return ""; }
        return v;
    }
    if (tipo == "si/no") {
        if (es_si(v)) return "si";
        if (es_no(v)) return "no";
        err = "has to be si (yes) or no";
        return "";
    }
    if (tipo == "texto") return v;
    const std::string dentro = valor_en_espanol(x.bandera, v);  // («gigant», «mixed»…)
    for (const std::string & o : partir(tipo, '|')) if (v == o || dentro == o) return o;
    err = "use " + valores_a_la_vista(tipo);
    for (char & c : err) if (c == '|') c = ',';
    return "";
}

// Pone en `a` lo guardado con «config» que no venga ya en la orden.  «--adivino no» y similares también valen en la
// orden para los ajustes si/no.
static void aplicar_config(Args & a) {
    for (const Ajuste & x : kAjustes) {
        if (std::string(x.valores) != "si/no") continue;
        const std::string k = std::string("--") + x.clave;
        if (k == x.bandera || !a.tiene(k)) continue;
        const std::string v = minus(a.str(k));
        a.v.erase(k);
        if (es_no(v)) a.v[x.bandera] = "1";
        else a.v.erase(x.bandera);
        a.v["--dicho-" + std::string(x.clave)] = "1";  // lo dijo la orden: no se toca con lo guardado
    }
    const json c = cargar_config();
    if (!c.contains("opciones") || !c["opciones"].is_object()) return;
    for (auto it = c["opciones"].begin(); it != c["opciones"].end(); ++it) {
        const Ajuste * x = buscar_ajuste(it.key());
        if (!x || !it.value().is_string()) continue;
        const std::string v = it.value().get<std::string>();
        if (std::string(x->valores) == "si/no") {
            if (a.tiene("--dicho-" + it.key()) || a.tiene(x->bandera)) continue;
            const bool positiva = std::string(x->bandera).rfind("--sin-", 0) != 0;  // --cpu: «si» la pone
            if (positiva ? v == "si" : v == "no") a.v[x->bandera] = "1";
        } else if (!a.tiene(x->bandera)) {
            if (it.key() == "especulativa" && a.tiene("--sin-especulativa")) continue;
            if (it.key() == "kv" && a.tiene("--kv-f16")) continue;
            a.v[x->bandera] = valor_en_espanol(x->bandera, v);  // (también los nombres de antes)
            if (it.key() == "pensar") a.v["--pensar-guardado"] = "1";  // (no lo dijo la orden)
        }
    }
}

static int cmd_config(const Args & a) {
    json c = cargar_config();
    if (!c.is_object()) c = json::object();
    if (!c.contains("opciones") || !c["opciones"].is_object()) c["opciones"] = json::object();
    json & op = c["opciones"];
    std::vector<std::string> s = a.sueltos;
    for (auto & x : s) x = recortar(x);
    const std::string q = s.empty() ? "ver" : minus(s[0]);
    auto mostrar = [&](const Ajuste & x) {
        const bool puesto = op.contains(x.clave);
        const std::string v = puesto ? valores_a_la_vista(op[x.clave].get<std::string>()) : "", clave = valores_a_la_vista(x.clave);
        std::string vs = valores_a_la_vista(x.valores);
        if (vs == "num") vs = "a number";
        for (size_t p = vs.find('|'); p != std::string::npos; p = vs.find('|', p)) vs.replace(p, 1, ", ");
        std::printf("  %s%-14s%s %s%-12s%s %s%s (%s)%s\n", CIAN, clave.c_str(), RESET, puesto ? VERDE : TENUE, puesto ? v.c_str() : "(normal)",
                    RESET, TENUE, x.ayuda, vs.c_str(), RESET);
    };
    if (q == "ver" || q == "lista" || q == "claves" || q == "list") {
        std::printf("\n%s⚙️  Default settings%s %s(%s)%s\n", NEGRITA, RESET, TENUE, ruta_txt(carpeta_usuario() / "config.json").c_str(), RESET);
        const std::string m = c.value("modelo", "");
        std::printf("  %s%-14s%s %s%-12s%s %smodel for chat and bench when none is given%s\n", CIAN, "modelo", RESET, m.empty() ? TENUE : VERDE,
                    m.empty() ? "(none)" : m.c_str(), RESET, TENUE, RESET);
        for (const Ajuste & x : kAjustes) mostrar(x);
        std::printf("\n  Change:  %scece-local-ai-run settings contexto 16384%s   ·   remove: %ssettings remove contexto%s   ·   all: %ssettings reset%s\n"
                    "  What you type in each command (--context 4096) wins over the saved value.\n",
                    CIAN, RESET, CIAN, RESET, CIAN, RESET);
        return 0;
    }
    if (q == "ruta" || q == "archivo") {
        std::printf("%s\n", ruta_txt(carpeta_usuario() / "config.json").c_str());
        return 0;
    }
    if (q == "reiniciar" || q == "reset") {
        c.erase("opciones");
        guardar_config(c);
        std::printf("%s✓ Factory settings%s (the default model stays).\n", VERDE, RESET);
        return 0;
    }
    if (q == "quitar" || q == "borrar" || q == "unset" || q == "remove") {
        if (s.size() < 2) { std::printf("Usage: cece-local-ai-run settings quitar <key>\n"); return 1; }
        std::string k = minus(s[1]);
        if (const Ajuste * x = buscar_ajuste(k)) k = x->clave;  // (también con sus otros nombres)
        if (k == "modelo") c.erase("modelo");
        else if (!buscar_ajuste(k)) { std::printf("%s✗ I don't know the setting «%s».%s See them with: cece-local-ai-run settings\n", ROJO, k.c_str(), RESET); return 1; }
        else op.erase(k);
        guardar_config(c);
        std::printf("%s✓ %s is back to the default.%s\n", VERDE, k.c_str(), RESET);
        return 0;
    }
    // config [poner] <clave> [valor]
    size_t i = (q == "poner" || q == "set") ? 1 : 0;
    if (s.size() <= i) { std::printf("Usage: cece-local-ai-run settings <key> <value>\n"); return 1; }
    std::string k = minus(s[i]);
    if (k.rfind("--", 0) == 0) k = k.substr(2);
    std::string valor;
    for (size_t j = i + 1; j < s.size(); ++j) valor += (valor.empty() ? "" : " ") + s[j];
    if (k == "modelo") {
        if (valor.empty()) { std::printf("%s\n", c.value("modelo", "(none)").c_str()); return 0; }
        fs::path f;
        std::string id;
        bool en_cat = false;
        Destino d;
        if (destino_de_texto(valor, d)) id = d.id();  // ☁️ un modelo por API
        else if (!resolver_modelo(valor, f, id, en_cat)) { std::printf("%s✗ «%s» isn't installed.%s\n", ROJO, valor.c_str(), RESET); return 1; }
        c["modelo"] = id;
        guardar_config(c);
        std::printf("%s✓ default model: %s%s\n", VERDE, id.c_str(), RESET);
        return 0;
    }
    if (k.rfind("censur", 0) == 0) {
        std::printf("%sCece doesn't change what a model accepts or refuses: every model keeps its original behavior.%s\n"
                    "What the agent may do on the computer: %scece settings permissions ask%s (it asks before each action), %sfree%s (without asking) or "
                    "%sadmin%s (without asking and as administrator).\n", AMARILLO, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET);
        return 1;
    }
    const Ajuste * x = buscar_ajuste(k);
    if (!x) { std::printf("%s✗ I don't know the setting «%s».%s See them with: cece-local-ai-run settings\n", ROJO, k.c_str(), RESET); return 1; }
    if (valor.empty()) { mostrar(*x); return 0; }
    // 🎮💽 Estos dos se comprueban con lo que hay en el equipo (y la gráfica se guarda por su nombre).
    if (k = x->clave; k == "disco" || k == "gpu") {
        Args b = a;
        b.sueltos = {valor};
        std::string e2;
        if (k == "disco") return cmd_disco(b);
        ggml_backend_load_all();
        Equipo e = detectar_equipo();
        return cmd_gpu(b, e);
    }
    std::string err;
    const std::string v = valor_ajuste(*x, valor, err);
    if (v.empty()) { std::printf("%s✗ %s: %s.%s\n", ROJO, x->clave, err.c_str(), RESET); return 1; }
    op[x->clave] = v;
    guardar_config(c);
    std::printf("%s✓ %s = %s%s %s(from now on, in every command)%s\n", VERDE, valores_a_la_vista(x->clave).c_str(), valores_a_la_vista(v).c_str(), RESET, TENUE, RESET);
    return 0;
}

// ⌨️ Autocompletado (Tab) para PowerShell y bash/zsh: órdenes, opciones, ajustes de «config» y sus valores.
//   PowerShell:  cece-local-ai-run completar powershell | Out-String | Invoke-Expression
//   bash:        source <(cece-local-ai-run completar bash)
static int cmd_completar(const Args & a) {
    const std::string sh = a.sueltos.empty() ? "powershell" : minus(a.sueltos[0]);
    static const char * kOrdenesTab[] = {"chat", "chats", "bench", "analyze", "install", "search", "models", "computer", "gpu", "disk", "gpus", "keys", "api-keys", "integrate", "tunnel", "voice", "mcp",
                                         "update", "use", "uninstall", "compress", "profile", "plugins", "settings", "completion", "help", "agent", "serve", "app", "engram", "optimize", "dflash", "quiz"};
    static const char * kOtras[] = {"--continuar", "--verbose", "--si", "--prompt", "--gen", "--rep", "--cuant", "--elegir", "--medir",
                                    "--todos", "--proveedor", "--url", "--externo-dir", "--externo-config", "--margen-vram", "--repetitivo", "--sin-mtp", "--sin-dflash",
                                    "--a-la-vez", "--cola", "--paralelo", "--carpeta", "--accion", "--kv-f16", "--sin-especulativa", "--version", "--borrar-original", "--sin-vision", "--vision", "--sin-engram", "--magnitude"};
    std::vector<std::string> ordenes(std::begin(kOrdenesTab), std::end(kOrdenesTab)), opciones(std::begin(kOtras), std::end(kOtras)),
        claves;
    std::vector<std::pair<std::string, std::string>> valores;  // clave/opción → valores separados por espacios
    for (const Ajuste & x : kAjustes) {
        claves.push_back(valores_a_la_vista(x.clave));
        const std::string b = x.bandera == std::string("--magnitude") ? "--gigant" : x.bandera;
        if (std::find(opciones.begin(), opciones.end(), b) == opciones.end()) opciones.push_back(b);
        std::string vs = valores_a_la_vista(x.valores);
        if (vs == "si/no") vs = "si no";
        else if (vs == "num" || vs == "texto") vs.clear();
        for (char & c : vs) if (c == '|') c = ' ';
        if (!vs.empty()) {
            valores.push_back({x.clave, vs});
            if (b.rfind("--sin-", 0) != 0) valores.push_back({b, vs});
        }
    }
    auto unir = [](const std::vector<std::string> & v, const char * sep, const char * com) {
        std::string r;
        for (const auto & x : v) r += (r.empty() ? "" : sep) + std::string(com) + x + com;
        return r;
    };
    if (sh == "powershell" || sh == "pwsh" || sh == "ps") {
        std::string tabla;
        for (const auto & [k, v] : valores) {
            std::vector<std::string> p = partir(v, ' ');
            tabla += "        '" + k + "' = @(" + unir(p, ",", "'") + ")\n";
        }
        std::printf(
            "# Tab completion for cece-local-ai-run (and the cece alias).  To keep it, add to your profile ($PROFILE):\n"
            "#   cece-local-ai-run completar powershell | Out-String | Invoke-Expression\n"
            "Register-ArgumentCompleter -Native -CommandName 'cece-local-ai-run','cece-local-ai-run.exe','cece','cece.cmd' -ScriptBlock {\n"
            "    param($palabra, $ast, $cursor)\n"
            "    $ordenes = @(%s)\n"
            "    $claves = @(%s)\n"
            "    $opciones = @(%s)\n"
            "    $valores = @{\n%s    }\n"
            "    $p = @($ast.CommandElements | ForEach-Object { $_.ToString() })\n"
            "    $i = if ($palabra -eq '') { $p.Count } else { $p.Count - 1 }\n"
            "    $antes = if ($i -ge 1) { $p[$i - 1] } else { '' }\n"
            "    $orden = if ($p.Count -ge 2) { $p[1] } else { '' }\n"
            "    $lista = @()\n"
            "    if ($antes -like '--*' -and $valores.ContainsKey($antes)) { $lista = $valores[$antes] }\n"
            "    elseif ($palabra -like '-*') { $lista = $opciones }\n"
            "    elseif ($i -le 1) { $lista = $ordenes }\n"
            "    elseif ($orden -in @('settings','config','configurar','ajustes')) {\n"
            "        if ($i -eq 2) { $lista = @('list','remove','reset','ruta','modelo') + $claves }\n"
            "        elseif ($i -eq 3 -and $p[2] -in @('remove','quitar')) { $lista = @('modelo') + $claves }\n"
            "        elseif ($i -eq 3 -and $valores.ContainsKey($p[2])) { $lista = $valores[$p[2]] }\n"
            "    }\n"
            "    elseif ($orden -eq 'plugins' -and $i -eq 2) { $lista = @('list','install','update','remove','on','off','allow','skills','new','test','lenguajes','carpeta','restaurar') }\n"
            "    elseif ($orden -in @('update','actualizar') -and $i -eq 2) { $lista = @('program','--all') }\n"
            "    elseif ($orden -in @('completion','completar') -and $i -eq 2) { $lista = @('powershell','bash') }\n"
            "    elseif ($orden -in @('compress','comprimir','cuantizar') -and $i -eq 3) { $lista = @('Q8_0','Q6_K','Q5_K_M','Q5_K_S','Q4_K_M','Q4_K_S','IQ4_XS','IQ4_NL','MXFP4_MOE','Q4_0','Q3_K_L','Q3_K_M','Q3_K_S','Q2_K') }\n"
            "    $lista | Where-Object { $_ -like \"$palabra*\" } | ForEach-Object {\n"
            "        [System.Management.Automation.CompletionResult]::new($_, $_, 'ParameterValue', $_)\n"
            "    }\n"
            "}\n",
            unir(ordenes, ",", "'").c_str(), unir(claves, ",", "'").c_str(), unir(opciones, ",", "'").c_str(), tabla.c_str());
        return 0;
    }
    if (sh == "bash" || sh == "zsh") {
        std::string casos;
        for (const auto & [k, v] : valores)
            if (k.rfind("--", 0) == 0) casos += "        " + k + ") COMPREPLY=($(compgen -W \"" + v + "\" -- \"$cur\")); return;;\n";
        std::string casos_clave;
        for (const auto & [k, v] : valores)
            if (k.rfind("--", 0) != 0) casos_clave += "                " + k + ") COMPREPLY=($(compgen -W \"" + v + "\" -- \"$cur\"));;\n";
        std::printf(
            "# Tab completion for cece-local-ai-run (and the cece alias).  To keep it, add to ~/.bashrc:\n"
            "#   source <(cece-local-ai-run completar bash)\n"
            "%s"
            "_cece_completar() {\n"
            "    local cur=\"${COMP_WORDS[COMP_CWORD]}\" prev=\"${COMP_WORDS[COMP_CWORD-1]}\"\n"
            "    case \"$prev\" in\n%s    esac\n"
            "    if [[ \"$cur\" == -* ]]; then COMPREPLY=($(compgen -W \"%s\" -- \"$cur\")); return; fi\n"
            "    if [[ $COMP_CWORD -eq 1 ]]; then COMPREPLY=($(compgen -W \"%s\" -- \"$cur\")); return; fi\n"
            "    case \"${COMP_WORDS[1]}\" in\n"
            "        settings|config|configurar|ajustes)\n"
            "            if [[ $COMP_CWORD -eq 2 ]]; then COMPREPLY=($(compgen -W \"list remove reset ruta modelo %s\" -- \"$cur\"))\n"
            "            elif [[ $COMP_CWORD -eq 3 && \"${COMP_WORDS[2]}\" =~ ^(remove|quitar)$ ]]; then COMPREPLY=($(compgen -W \"modelo %s\" -- \"$cur\"))\n"
            "            elif [[ $COMP_CWORD -eq 3 ]]; then\n"
            "                case \"${COMP_WORDS[2]}\" in\n%s                esac\n"
            "            fi;;\n"
            "        plugins) [[ $COMP_CWORD -eq 2 ]] && COMPREPLY=($(compgen -W \"list new test lenguajes carpeta restaurar\" -- \"$cur\"));;\n"
            "        update|actualizar) [[ $COMP_CWORD -eq 2 ]] && COMPREPLY=($(compgen -W \"program --all\" -- \"$cur\"));;\n"
            "        completion|completar) [[ $COMP_CWORD -eq 2 ]] && COMPREPLY=($(compgen -W \"powershell bash\" -- \"$cur\"));;\n"
            "        compress|comprimir|cuantizar) [[ $COMP_CWORD -eq 3 ]] && COMPREPLY=($(compgen -W \"Q8_0 Q6_K Q5_K_M Q5_K_S Q4_K_M Q4_K_S IQ4_XS IQ4_NL MXFP4_MOE Q4_0 Q3_K_L Q3_K_M Q3_K_S Q2_K\" -- \"$cur\"));;\n"
            "    esac\n"
            "}\n"
            "complete -F _cece_completar cece-local-ai-run cece\n",
            sh == "zsh" ? "autoload -U +X bashcompinit && bashcompinit\n" : "", casos.c_str(), unir(opciones, " ", "").c_str(),
            unir(ordenes, " ", "").c_str(), unir(claves, " ", "").c_str(), unir(claves, " ", "").c_str(), casos_clave.c_str());
        return 0;
    }
    std::printf("Usage: cece-local-ai-run complete powershell|bash\n");
    return 1;
}

// 🎮 Con qué gráficas (--gpu) y por dónde (--backend).
static PreferenciasGpu preferencias_gpu(const Args & a, bool avisar) {
    PreferenciasGpu pref;
    std::string bks = a.str("--backend", std::getenv("CECE_BACKEND") ? std::getenv("CECE_BACKEND") : "");
    // 🦀 nvdriver (github.com/nvdriver/nvdriver): un driver del núcleo de Linux para NVIDIA que hace funcionar el CUDA de
    // siempre.  Elegirlo es usar CUDA; si su módulo (nvidia_rs) no está cargado, se avisa y va con el driver de NVIDIA.
    if (minus(recortar(bks)) == "nvdriver") {
#if defined(__linux__)
        const bool cargado = driver_nvidia() == "nvdriver";
        if (avisar)
            std::printf(cargado ? "%s🦀 nvdriver (nvidia_rs) loaded: the graphics card runs with CUDA on nvdriver.%s\n"
                                : "%s⚠ nvdriver isn't loaded (install it separately: github.com/nvdriver/nvdriver); going on with CUDA on the NVIDIA driver.%s\n",
                        cargado ? VERDE : AMARILLO, RESET);
#else
        if (avisar) std::printf("%s⚠ nvdriver only exists on Linux: here the graphics card runs as usual (CUDA or Vulkan).%s\n", AMARILLO, RESET);
#endif
        bks = "cuda";
    }
    for (auto & b : partir(bks, ',')) if (!recortar(b).empty()) pref.backends.push_back(recortar(b));
    pref.elegir = a.str("--gpu");
    pref.sin_gpu = a.tiene("--cpu") || minus(bks) == "cpu";
    return pref;
}

// 🎮 Las que eligió el usuario y ahora no están: se dice cuál falta, por qué y con qué se sigue.  Y si no eligió ninguna, la dedicada
// que no va (`al_usarla`: solo si se va a abrir un modelo).
static void avisar_gpus(const Equipo & e, bool al_usarla) {
    std::string usa;
    for (const Gpu & g : e.gpus) usa += (usa.empty() ? "" : " + ") + nombre_gpu(g);
    if (usa.empty()) usa = "the CPU";
    if (!e.gpus_que_faltan.empty()) {
        std::string faltan, por_que;
        for (const auto & x : e.gpus_que_faltan) {
            faltan += (faltan.empty() ? "" : ", ") + x;
            for (const GpuParada * p : elegir_paradas(x, e.paradas)) if (por_que.empty()) por_que = p->por_que;
        }
        std::printf("%s⚠ The graphics card you chose isn't there now: %s%s Using %s. To choose again: cece gpu%s\n", AMARILLO, faltan.c_str(),
                    por_que.empty() ? " (many laptops turn it off on battery)." : (" — " + por_que).c_str(), usa.c_str(), RESET);
        return;
    }
    if (!al_usarla || (e.gpus_a_mano && !e.gpus_todas)) return;
    for (const GpuParada & p : e.paradas)
        if (p.avisar) std::printf("%s⚠ %s: %s Meanwhile, it uses %s.%s\n", AMARILLO, p.nombre.c_str(), p.por_que.c_str(), usa.c_str(), RESET);
}

static OpcionesCece opciones_cece(const Args & a, const InfoModelo * m = nullptr, const Equipo * e = nullptr) {
    OpcionesCece o;
    o.ram_expertos_gb = a.num("--ram-expertos", 0);
    o.adivino = !a.tiene("--sin-adivino");
    o.kv = precision_estricta(a) || a.tiene("--kv-f16") ? "f16" : minus(a.str("--kv", "auto"));
    o.adivino_extra = std::clamp((int) a.num("--adivino-extra", 0), 0, 64);
    if (a.tiene("--cpu")) o.gpu = -2;
    else if (e && e->gpus_a_mano) {  // 🎮 las elegidas, con el número que les da Vulkan (no es el de la lista)
        for (const Gpu & g : e->gpus) if (g.vulkan >= 0) o.gpus.push_back(g.vulkan);
        if (o.gpus.empty()) o.gpu = -2;  // (ninguna, o Vulkan no ve la elegida: mejor la CPU que otra que no se ha elegido)
    }
    o.vram_gb = a.num("--vram", 0);
    if (g_perfil && !a.tiene("--vram") && g_perfil->vram > 0) o.vram_gb = g_perfil->vram * 0.9;
    if (g_perfil && !a.tiene("--ram-expertos")) o.ram_expertos_gb = std::max(1.0, g_perfil->ram - 3 - 4);
    // Reparto de expertos entre la gráfica y la RAM: por partes iguales salvo que se indique otra cosa.
    //   --expertos-gpu N  → N por capa en la gráfica y el resto en la RAM
    //   --expertos-ram N  → N por capa en la RAM y el resto en la gráfica
    // Se traduce a GB con el tamaño real de los expertos de este modelo y se ajusta a la VRAM y la RAM libres de verdad
    // (el núcleo cuenta en GiB).  Sin gráfica, todos van a la RAM.
    if (m && m->es_moe() && m->expertos > 0 && !a.tiene("--ram-expertos") && !a.tiene("--vram")) {
        constexpr double GiB = 1073741824.0;
        const int total = m->expertos;
        const double por_experto = (double) m->bytes_expertos / total;  // bytes de un experto en todas las capas
        const double densos = (double) m->bytes_densos(), margen = 1.5 * GiB;    // KV, cálculo y búferes
        const double vram = (e && !a.tiene("--cpu")) ? (double) e->vram_libre() * 0.9 : 0;
        // En la RAM, antes que los expertos: los pesos densos si no van a la gráfica, y la K/V y el cálculo (margen).
        const double densos_ram = vram > densos + margen ? 0 : densos;
        const double ram = e ? std::max(0.0, (double) e->ram_libre * 0.85 - densos_ram - margen) : 0;
        std::string notas;
        int en_gpu = total / 2;
        if (a.tiene("--expertos-gpu")) en_gpu = std::clamp((int) a.num("--expertos-gpu", 0), 0, total);
        else if (a.tiene("--expertos-ram")) en_gpu = total - std::clamp((int) a.num("--expertos-ram", 0), 0, total);
        if (e && vram <= 0) {
            if (en_gpu > 0 && (a.tiene("--expertos-gpu") || a.tiene("--expertos-ram"))) notas += " · no graphics card: all go to RAM";
            en_gpu = 0;
        } else if (e && en_gpu > 0 && densos + en_gpu * por_experto + margen > vram) {
            const int caben = std::clamp((int) ((vram - densos - margen) / por_experto), 0, total);
            notas += fmt(" · only %d fit on the GPU", caben);
            en_gpu = caben;
        }
        const int en_ram = total - en_gpu;
        double bytes_ram = en_ram * por_experto;
        // (con muy poca RAM, `ram` es 0: tampoco caben, aunque el núcleo siempre guarda unos cuantos)
        const bool no_caben = e && e->ram_libre > 0 && bytes_ram > ram;
        if (no_caben) bytes_ram = ram;
        // Sin gráfica y con los expertos holgados en la RAM, el núcleo los lee directamente del archivo (sin cocina ni
        // adivino, que aquí solo añadirían trabajo): es lo más rápido.  Si no, la cocina guarda los que quepan (+3 %
        // por el relleno de cada experto, para que quepan todos los que se calcularon).
        const bool holgados = en_gpu == 0 && e && (double) m->bytes_expertos < 0.5 * (double) e->ram_libre;
        // Si no caben todos en la RAM, el tamaño lo decide el núcleo (0 = automático), que ya sabe lo que ocupa la K/V.
        o.ram_expertos_gb = holgados || no_caben ? 0 : std::max(0.25, bytes_ram * 1.03 / GiB);
        if (en_gpu > 0) o.vram_gb = (densos + en_gpu * por_experto + margen) / GiB;
        // Sin gráfica dedicada no se apaga la GPU del núcleo: puede usar una integrada o su propio Vulkan para lo denso.
        const std::string donde = no_caben ? fmt("%d: the most used in RAM, the rest from the SSD", en_ram)
                                           : fmt("%d in RAM (%s)", en_ram, gb((uint64_t) bytes_ram).c_str());
        if (en_gpu > 0)
            std::printf("%sExperts per layer: %d on the GPU (%s of VRAM with the dense part) · %s%s%s\n", TENUE, en_gpu,
                        gb((uint64_t) (o.vram_gb * GiB)).c_str(), donde.c_str(), notas.c_str(), RESET);
        else if (no_caben)
            std::printf("%sExperts per layer: %s%s%s\n", TENUE, donde.c_str(), notas.c_str(), RESET);
        else
            std::printf("%sExperts per layer: all %d in RAM (%s)%s%s\n", TENUE, en_ram, gb((uint64_t) bytes_ram).c_str(),
                        notas.c_str(), RESET);
    }
    o.perfil = !a.tiene("--sin-perfil");
    o.lote = (int) a.num("--lote", 0);
    o.especulativa = !a.tiene("--sin-especulativa") && minus(a.str("--especulativa", "auto")) != "no";
    o.borrador_propio = minus(a.str("--especulativa", "auto")) != "ngram";  // ngram: solo lo ya escrito
    o.borrador = (int) a.num("--borrador", 6);
    // 🔀 Quién lee el prompt: --leer ik|llama|cece|auto.  Lo normal: ik_llama.cpp lee todos los tokens del prompt y el
    // motor propio escribe todos los de la respuesta (--motor mixto es lo mismo).
    const bool leer_pedido = a.tiene("--leer");
    std::string leer = minus(a.str("--leer", "ik"));
    if (leer == "llama" || leer == "llama.cpp") {
        std::printf("%s🔀 --reader llama: in the mixed engine ik_llama.cpp reads now (llama.cpp is only the backup).%s\n", TENUE, RESET);
        leer = "ik";
    }
    if (leer == "ik_llama" || leer == "ik_llama.cpp" || leer == "ik-llama" || leer == "externo" || leer == "mixto") leer = "ik";
    if (leer == "propio" || leer == "nucleo") leer = "cece";
    if (leer != "ik" && leer != "cece" && leer != "auto") {
        std::printf("%s⚠ --reader %s doesn't exist (ik, cece or auto): using ik.%s\n", AMARILLO, leer.c_str(), RESET);
        leer = "ik";
    }
    o.leer = leer;
    o.leer_pedido = leer_pedido;
    return o;
}

static Opciones opciones_motor(const Args & a) {
    Opciones o;
    o.contexto_auto = !a.tiene("--contexto");
    o.contexto = (uint32_t) std::max(512.0, a.num("--contexto", Opciones::kContexto));
    o.kv = a.tiene("--kv-f16") ? "f16" : a.str("--kv", "auto");
    if (precision_estricta(a)) o.kv = "f16";  // como llama.cpp de serie: la K/V en 8 bits cambia los números
    o.forzar_cpu = a.tiene("--cpu");
    o.margen_vram_gb = a.num("--margen-vram", 0.6);
    o.especulativo = a.tiene("--sin-especulativa") ? "no" : a.str("--especulativa", "auto");
    o.carga = a.str("--carga", "auto");
    o.hilos = (int) a.num("--hilos", 0);
    o.lote = (int) a.num("--lote", 0);
    o.borrador = (int) a.num("--borrador", 0);
    return o;
}

// ------------------------------------------------------------------ "lo lee y entiende qué necesita"
static void explicar_modelo(const InfoModelo & m, const Equipo & e) {
    std::printf("\n%s📖 Got it:%s %s%s%s (architecture %s%s%s)\n", NEGRITA, RESET, NEGRITA,
                m.nombre.empty() ? ruta_txt(m.archivos[0].filename()).c_str() : m.nombre.c_str(), RESET, CIAN, m.arch.c_str(), RESET);
    std::printf("   %s · %.1fB parameters", gb(m.bytes_total).c_str(), m.params_total / 1e9);
    if (m.es_moe())
        std::printf(" · MoE: %d experts, %d per token → ≈ %.1fB active", m.expertos, m.expertos_usados, m.params_activos() / 1e9);
    else
        std::printf(" · dense (uses every weight for each token)");
    std::printf("\n   main quantization %s · %d layers · training context %llu · %zu file(s)%s\n",
                m.tipo_principal.c_str(), m.capas, (unsigned long long) m.contexto_entrenado, m.archivos.size(),
                m.tiene_plantilla ? " · has a chat template" : "");
    if (m.bytes_tablas) std::printf("   n-gram/Engram table of %s: it can stay on the SSD\n", gb(m.bytes_tablas).c_str());
    if (m.capas_mtp > 0) std::printf("   ⚡ has an MTP head (%d layer%s): it can guess several tokens per step\n", m.capas_mtp, m.capas_mtp == 1 ? "" : "s");
    else if (!m.mtp_aparte.empty()) std::printf("   ⚡ separate MTP head: %s\n", ruta_txt(m.mtp_aparte.filename()).c_str());
    if (m.recurrente) std::printf("   🔁 recurrent/hybrid memory: keeps a checkpoint per turn so the chat isn't reread\n");
    const uint64_t rapida = (e.memoria_unificada ? 0 : e.vram_libre()) + e.ram_libre;
    std::printf("   It reads ≈ %s per token. Your free fast memory: %s → %s\n", gb(m.bytes_activos()).c_str(),
                gb(rapida).c_str(),
                m.bytes_total - m.bytes_tablas <= rapida ? "it fits entirely in memory"
                                                         : "it doesn't fit entirely: the rest will come from the SSD");
}

// ------------------------------------------------------------------ instalar
struct Instalado {
    bool ok = false;
    std::string id;
    fs::path archivo;
};

static std::vector<Cuant> archivos_de_repo(const std::string & repo, std::string & err, std::vector<ArchivoRepo> * todos = nullptr) {
    std::vector<ArchivoRepo> arch;
    if (!hf_archivos(repo, arch, err)) return {};
    if (todos) *todos = arch;
    return agrupar_cuant(arch);
}

// ⚡ La cabeza MTP que algunos repos publican aparte (mtp-<modelo>-<cuant>.gguf): la de la misma cuantización o la
// más parecida, en la carpeta del modelo o en la raíz del repo.
static std::string elegir_mtp(const std::vector<ArchivoRepo> & todos, const std::string & primero) {
    const std::string carpeta = primero.rfind('/') == std::string::npos ? "" : primero.substr(0, primero.rfind('/') + 1);
    const int bits = bits_en_nombre(primero);
    std::string mejor;
    int mejor_dif = 1 << 30;
    for (const auto & f : todos) {
        const std::string base = f.ruta.substr(f.ruta.rfind('/') == std::string::npos ? 0 : f.ruta.rfind('/') + 1);
        const std::string b = minus(base), dir = f.ruta.substr(0, f.ruta.size() - base.size());
        if (!termina(b, ".gguf") || !(empieza(b, "mtp") || contiene(b, "-mtp-") || contiene(b, "mtp-only"))) continue;
        if (!dir.empty() && dir != carpeta) continue;
        const int dif = std::abs(bits_en_nombre(base) - bits) * 2 + (dir == carpeta ? 0 : 1);
        if (dif < mejor_dif) { mejor_dif = dif; mejor = f.ruta; }
    }
    return mejor;
}

// 👁 El proyector de imágenes (mmproj-….gguf) del repo: en la carpeta del modelo o en la raíz; mejor F16, BF16 o Q8_0
// (F32 pesa el doble sin ganar nada visible).
static std::string elegir_mmproj(const std::vector<ArchivoRepo> & todos, const std::string & primero) {
    const std::string carpeta = primero.rfind('/') == std::string::npos ? "" : primero.substr(0, primero.rfind('/') + 1);
    std::string mejor;
    int mejor_p = 1 << 30;
    for (const auto & f : todos) {
        const std::string base = f.ruta.substr(f.ruta.rfind('/') == std::string::npos ? 0 : f.ruta.rfind('/') + 1);
        const std::string b = minus(base), dir = f.ruta.substr(0, f.ruta.size() - base.size());
        if (!termina(b, ".gguf") || !contiene(b, "mmproj")) continue;
        if (!dir.empty() && dir != carpeta) continue;
        const int prec = contiene(b, "bf16") ? 1 : contiene(b, "f16") ? 0 : contiene(b, "q8_0") ? 2 : contiene(b, "f32") ? 4 : 3;
        const int p = prec * 2 + (dir == carpeta ? 0 : 1);
        if (p < mejor_p) { mejor_p = p; mejor = f.ruta; }
    }
    return mejor;
}

// 👁 Descarga el proyector de imágenes junto al modelo (si el repo lo tiene).  Devuelve la ruta local o "".
static std::string bajar_mmproj(const std::string & repo, const std::vector<ArchivoRepo> & todos, const std::string & primero,
                                const fs::path & carpeta_local) {
    const std::string mm = elegir_mmproj(todos, primero);
    if (mm.empty()) return "";
    const std::string base = mm.substr(mm.rfind('/') == std::string::npos ? 0 : mm.rfind('/') + 1);
    const uint64_t bytes = bytes_en(todos, mm);
    std::printf("⬇️  %s %s(%s · vision: sees images, files and the screen)%s\n", base.c_str(), TENUE, gb(bytes).c_str(), RESET);
    std::string err;
    if (descargar(repo, mm, carpeta_local / ruta(base), bytes, err)) return ruta_txt(carpeta_local / ruta(base));
    std::printf("   %s⚠ %s (the model works anyway, without seeing images; install it again to retry)%s\n", AMARILLO, err.c_str(), RESET);
    return "";
}

static Instalado instalar(const std::string & spec_in, const Args & a, const Equipo & e) {
    Instalado res;
    json cat = cargar_catalogo();
    std::string spec = recortar(spec_in), cuant = a.str("--cuant");
    std::error_code ec;
    if (!fs::exists(ruta(spec), ec)) spec = limpiar_pegado(spec);  // 🔗 «gguf: [título](https://…)» → el enlace
    if (spec.empty()) { std::printf("%s✗ Which model? Paste its link after the command.%s\n", ROJO, RESET); return res; }

    // 1. Un .gguf que ya tienes.
    if (termina(minus(spec), ".gguf") && fs::exists(ruta(spec), ec)) {
        const fs::path p = fs::absolute(ruta(spec), ec);
        const InfoModelo m = leer_gguf(p);
        if (!m.ok) { std::printf("%s✗ %s%s\n", ROJO, m.error.c_str(), RESET); return res; }
        json ent = {{"id", slug(nombre_suelto(p), 48)}, {"nombre", m.nombre.empty() ? nombre_suelto(p) : m.nombre},
                    {"tipo", m.es_moe() ? "MoE" : "denso"}, {"repo", ""}, {"buscar", ""}, {"nota", "local file"}};
        if (json * x = buscar_entrada(cat, ent["id"])) ent = *x;
        ent["instalado"] = {{"cuant", m.tipo_principal}, {"archivo", ruta_txt(p)}, {"bytes", m.bytes_total}, {"fecha", ahora()}};
        bool sustituido = false;
        for (auto & x : cat["modelos"]) if (x["id"] == ent["id"]) { x = ent; sustituido = true; }
        if (!sustituido) cat["modelos"].push_back(ent);
        guardar_catalogo(cat);
        json cfg = cargar_config();
        if (!cfg.contains("modelo")) { cfg["modelo"] = ent["id"]; guardar_config(cfg); }
        explicar_modelo(m, e);
        res = {true, ent["id"].get<std::string>(), p};
        return res;
    }

    // 2. Un enlace: la página de un modelo en Hugging Face (o de una carpeta o un archivo suyo), o un .gguf de otra web.
    EnlaceHF enlace;
    if (empieza(minus(spec), "http://") || empieza(minus(spec), "https://")) {
        enlace = leer_enlace_hf(spec);
        if (!enlace.error.empty()) { std::printf("%s✗ %s.%s\n", ROJO, enlace.error.c_str(), RESET); return res; }
    }
    if (!enlace.es && (empieza(minus(spec), "http://") || empieza(minus(spec), "https://"))) {
        const size_t corte = spec.find_first_of("?#");
        const std::string camino = spec.substr(0, corte), cola = corte == std::string::npos ? "" : spec.substr(corte);
        std::string nombre = url_decodificar(camino.substr(camino.rfind('/') + 1));
        if (!termina(minus(nombre), ".gguf") || nombre.find_first_of("/\\:") != std::string::npos) {
            std::printf("%s✗ That link isn't a .gguf file or a model page on Hugging Face.%s\n", ROJO, RESET);
            return res;
        }
        // (un modelo partido: todos sus trozos)
        std::vector<std::pair<std::string, std::string>> trozos = {{spec, nombre}};
        std::smatch m;
        static const std::regex partido(R"(-(\d{5})-of-(\d{5})\.gguf$)", std::regex::icase);
        if (std::regex_search(nombre, m, partido)) {
            const int n = std::atoi(m[2].str().c_str());
            const std::string viejo = m[0].str();
            if (n > 1 && n < 1000 && termina(camino, viejo)) {
                trozos.clear();
                for (int i = 1; i <= n; ++i) {
                    const std::string otro = fmt("-%05d", i) + viejo.substr(6);
                    trozos.push_back({camino.substr(0, camino.size() - viejo.size()) + otro + cola, nombre.substr(0, nombre.size() - viejo.size()) + otro});
                }
            }
        }
        const fs::path dir = carpeta_modelos() / slug(trozos[0].second, 48);
        std::string err;
        for (const auto & [url, n] : trozos) {
            std::printf("⬇️  %s\n", n.c_str());
            if (!descargar_url(url, dir / ruta(n), err)) { std::printf("%s✗ %s%s\n", ROJO, err.c_str(), RESET); return res; }
        }
        Args b = a;
        return instalar(ruta_txt(dir / ruta(trozos[0].second)), b, e);
    }

    // 3. hf:usuario/repo[:CUANT], usuario/repo[:CUANT] o un nombre del catálogo[:CUANT].
    if (enlace.es) spec = enlace.repo;
    if (empieza(minus(spec), "hf:")) spec = spec.substr(3);
    if (const size_t dp = spec.rfind(':'); !enlace.es && dp != std::string::npos && dp > 0) {
        if (cuant.empty()) cuant = spec.substr(dp + 1);
        spec = spec.substr(0, dp);
    }
    std::string err;
    // 🧭 La página de un modelo que no está en GGUF (el original, un AWQ…): a la de sus GGUF.
    std::string original;
    if (enlace.es ? enlace.archivo.empty() : contiene(spec, "/") && buscar_entrada(cat, spec) == nullptr) {
        bool sabido = false;
        for (const auto & x : cat["modelos"])
            if (x.contains("instalado") && (minus(x.value("origen", "")) == minus(spec) || x.value("repo", "") == spec)) { spec = x.value("repo", spec); sabido = true; break; }
        if (!sabido && !a_sus_gguf(spec, e, disco_libre(carpeta_modelos()), original, err, [](const std::string & t) { std::printf("%s\n", t.c_str()); std::fflush(stdout); }) && enlace.es) {
            std::printf("%s✗ %s%s\n", ROJO, err.c_str(), RESET);
            return res;
        }
        err.clear();
        if (enlace.es) enlace.repo = spec;
        if (!original.empty()) enlace.carpeta.clear();
    }
    json * ent = buscar_entrada(cat, spec);
    if (ent == nullptr && contiene(spec, "/")) {
        // (dos usuarios pueden llamar igual a su repo: el segundo lleva el usuario en el nombre)
        std::string id = slug(spec.substr(spec.find('/') + 1), 48), nombre = spec.substr(spec.find('/') + 1);
        for (const auto & x : cat["modelos"])
            if (x.value("id", "") == id) { id = slug(spec, 60); nombre = spec; break; }
        cat["modelos"].push_back({{"id", id}, {"nombre", nombre},
                                  {"tipo", "?"}, {"repo", spec}, {"alternativas", json::array()}, {"buscar", spec.substr(spec.find('/') + 1)},
                                  {"nota", "added by hand"}, {"autodescubierto", true}, {"descubierto", ahora()}});
        ent = &cat["modelos"].back();
    }
    if (ent == nullptr) {
        // 🔎 No está en el catálogo: se busca en Hugging Face y el catálogo se actualiza solo.
        std::printf("🔎 %s isn't in the catalog: searching Hugging Face…\n", spec.c_str());
        const auto encontrados = hf_buscar(spec, err);
        if (encontrados.empty()) {
            std::printf("%s✗ I found no GGUF for «%s»%s%s\n", ROJO, spec.c_str(), err.empty() ? "" : (": " + err).c_str(), RESET);
            return res;
        }
        size_t elegido = 0;
        if (a.tiene("--elegir")) {
            for (size_t i = 0; i < encontrados.size() && i < 8; ++i)
                std::printf("  %s%zu%s %s %s(%lld downloads)%s\n", CIAN, i + 1, RESET, encontrados[i].id.c_str(), TENUE,
                            encontrados[i].descargas, RESET);
            std::printf("Which one? [1] ");
            std::string r;
            if (leer_linea(r) && !recortar(r).empty()) elegido = (size_t) std::max(1, std::atoi(r.c_str())) - 1;
            elegido = std::min(elegido, encontrados.size() - 1);
        }
        json alt = json::array();
        for (size_t i = 0; i < encontrados.size() && alt.size() < 3; ++i)
            if (i != elegido) alt.push_back(encontrados[i].id);
        cat["modelos"].push_back({{"id", slug(spec, 48)}, {"nombre", spec}, {"tipo", "?"}, {"repo", encontrados[elegido].id},
                                  {"alternativas", alt}, {"buscar", spec}, {"nota", "added automatically from Hugging Face"},
                                  {"autodescubierto", true}, {"descubierto", ahora()}});
        ent = &cat["modelos"].back();
        guardar_catalogo(cat);
        std::printf("📒 Catalog updated: %s%s%s → %s\n", NEGRITA, spec.c_str(), RESET, encontrados[elegido].id.c_str());
    }

    // 🩹 Instalaciones rotas de antes: se instaló un archivo que no es el modelo (el borrador DFlash de un repo, por
    // ejemplo, que se colaba como una cuantización de 0,2 GB).  Se quita y se instala bien.
    if (ent->contains("instalado") && (*ent)["instalado"].is_object()) {
        const fs::path f = ruta((*ent)["instalado"].value("archivo", ""));
        bool roto = !f.empty() && es_acompanante(ruta_txt(f.filename()));
        if (!roto && fs::exists(f, ec)) {
            std::string arq;
            int capas = 0;
            bool solo = false;
            roto = cabecera_mtp(f, arq, capas, solo) && (arch_de_borrador(arq) || solo);
        }
        if (roto) {
            std::printf("%s🩹 The installation of %s was wrong: only «%s» was downloaded, which isn't the model (it's a file that "
                        "comes with it). Redoing it.%s\n", AMARILLO, ent->value("nombre", spec).c_str(), ruta_txt(f.filename()).c_str(), RESET);
            // Fuera lo que se bajó entonces (solo si está en la carpeta de modelos y no es un modelo).
            for (const char * k : {"archivo", "mtp"}) {
                const fs::path x = ruta((*ent)["instalado"].value(k, ""));
                if (x.empty() || !fs::exists(x, ec) || !es_acompanante(ruta_txt(x.filename()))) continue;
                if (carpeta_modelos_de(x).empty()) continue;
                if (fs::remove(x, ec)) std::printf("%s   🗑 %s%s\n", TENUE, ruta_txt(x.filename()).c_str(), RESET);
            }
            ent->erase("instalado");
            ent->erase("cuantizaciones");
            guardar_catalogo(cat);
            ent = buscar_entrada(cat, spec);
            if (ent == nullptr) { std::printf("%s✗ I can't find «%s» in the catalog%s\n", ROJO, spec.c_str(), RESET); return res; }
        }
    }

    // ¿Ya está instalado (y no se pide otra cuantización)?
    if (ent->contains("instalado") && cuant.empty() && enlace.archivo.empty() && enlace.carpeta.empty() && fs::exists(ruta((*ent)["instalado"].value("archivo", "")), ec)) {
        const fs::path arch = ruta((*ent)["instalado"].value("archivo", ""));
        // 👁 Instalado antes de que se bajara la visión: si el repo tiene mmproj, se completa ahora.
        if (!a.tiene("--sin-vision") && !ent->value("repo", "").empty() && buscar_mmproj(leer_gguf(arch)).empty() &&
            !ent->value("sin_mmproj", false)) {
            std::vector<ArchivoRepo> todos;
            std::string e2;
            const std::string repo = (*ent)["repo"];
            if (hf_archivos(repo, todos, e2)) {
                std::string primero_repo;  // el archivo del repo que corresponde al instalado
                for (const auto & f : todos)
                    if (f.ruta.size() >= ruta_txt(arch.filename()).size() &&
                        f.ruta.substr(f.ruta.size() - ruta_txt(arch.filename()).size()) == ruta_txt(arch.filename()))
                        primero_repo = f.ruta;
                const std::string mm = bajar_mmproj(repo, todos, primero_repo, arch.parent_path());
                cat = cargar_catalogo();
                if (json * x = buscar_entrada(cat, ent->value("id", ""))) {
                    if (!mm.empty()) { (*x)["instalado"]["mmproj"] = mm; (*x)["vision"] = true; }
                    else if (elegir_mmproj(todos, primero_repo).empty()) (*x)["sin_mmproj"] = true;  // no volver a preguntar
                    guardar_catalogo(cat);
                }
                ent = buscar_entrada(cat, spec);
                if (ent == nullptr) { res = {true, "", arch}; return res; }
            }
        }
        std::printf("%s✓ %s is already installed%s (%s%s). Chat with: %scece-local-ai-run chat %s%s\n", VERDE,
                    ent->value("nombre", spec).c_str(), RESET, (*ent)["instalado"].value("cuant", "").c_str(),
                    buscar_mmproj(leer_gguf(arch)).empty() ? "" : " · 👁 sees images", CIAN, ent->value("id", "").c_str(), RESET);
        res = {true, ent->value("id", ""), arch};
        return res;
    }

    // Archivos del repo (si falla: alternativas y después búsqueda).
    std::vector<std::string> repos;
    if (!ent->value("repo", "").empty()) repos.push_back((*ent)["repo"]);
    if (enlace.es) repos = {enlace.repo};  // 🔗 con un enlace, ese y ningún otro
    else for (const auto & x : ent->value("alternativas", json::array())) repos.push_back(x);
    std::string repo;
    std::vector<Cuant> cuants;
    std::vector<ArchivoRepo> todos;
    for (const auto & r : repos) {
        cuants = archivos_de_repo(r, err, &todos);
        if (!cuants.empty()) { repo = r; break; }
        if (enlace.es) {
            std::printf("%s✗ %s%s\n", ROJO, err.empty() ? (r + " has no GGUF model").c_str() : (r + ": " + err).c_str(), RESET);
            return res;
        }
        std::printf("%s   %s doesn't answer or has no GGUF; trying another source…%s\n", TENUE, r.c_str(), RESET);
    }
    if (cuants.empty()) {
        const std::string q = ent->value("buscar", "").empty() ? ent->value("nombre", spec) : ent->value("buscar", "");
        for (const auto & f : hf_buscar(q, err)) {
            cuants = archivos_de_repo(f.id, err, &todos);
            if (!cuants.empty()) { repo = f.id; break; }
        }
    }
    if (cuants.empty()) {
        std::printf("%s✗ I found no GGUF files for %s%s%s\n", ROJO, ent->value("nombre", spec).c_str(),
                    err.empty() ? "" : (" (" + err + ")").c_str(), RESET);
        return res;
    }
    if (repo != ent->value("repo", "")) (*ent)["repo"] = repo;  // la fuente que funciona queda guardada
    (*ent)["cuantizaciones"] = json::array();
    for (const auto & c : cuants) (*ent)["cuantizaciones"].push_back({{"nombre", c.nombre}, {"gb", std::round(c.bytes / 1e8) / 10}});
    (*ent)["comprobado"] = ahora();
    if (!original.empty()) (*ent)["origen"] = original;
    guardar_catalogo(cat);

    const std::string id = (*ent)["id"];
    const fs::path dir = carpeta_modelos() / id;
    // 🔗 El enlace era de una carpeta o de un archivo del repo: solo eso.
    if (cuant.empty() && (!enlace.carpeta.empty() || !enlace.archivo.empty())) {
        const std::string carpeta = !enlace.archivo.empty() ? enlace.archivo.substr(0, enlace.archivo.rfind('/') + 1) : enlace.carpeta;
        const auto con_archivo = [&](const std::vector<Cuant> & v) {
            for (const auto & c : v)
                if (std::find(c.archivos.begin(), c.archivos.end(), enlace.archivo) != c.archivos.end()) return c.nombre;
            return std::string();
        };
        if (!enlace.archivo.empty()) cuant = con_archivo(cuants);
        if (cuant.empty()) {
            std::vector<ArchivoRepo> suyos;
            for (const auto & f : todos) if (empieza(f.ruta, carpeta)) suyos.push_back(f);
            cuants = agrupar_cuant(suyos);
            if (!enlace.archivo.empty()) cuant = con_archivo(cuants);
        }
        if (cuants.empty() || (!enlace.archivo.empty() && cuant.empty())) {
            const std::string que = !enlace.archivo.empty() ? enlace.archivo : enlace.carpeta;
            const bool esta = std::any_of(todos.begin(), todos.end(), [&](const ArchivoRepo & f) { return empieza(f.ruta, que); });
            std::printf("%s✗ «%s» %s%s\n", ROJO, que.c_str(), esta ? "isn't a model: it's a file that comes with one. Paste the link of the model."
                                                                     : "isn't in that repo.", RESET);
            return res;
        }
    }
    for (auto & c : cuants)  // (lo que ya se bajó en otro intento no hace falta en el disco)
        for (const auto & f : c.archivos) {
            const fs::path x = dir / c.nombre / ruta(f.substr(f.rfind('/') == std::string::npos ? 0 : f.rfind('/') + 1));
            fs::path parte = x;
            parte += ".part";
            for (const auto & y : {x, parte}) if (const auto n = fs::file_size(y, ec); !ec) c.bajado += n;
        }
    if (const fs::path f = carpeta_modelos_que_falta(); !f.empty())
        std::printf("%s⚠ The disk you chose for the models isn't connected (%s): this one goes to %s%s\n", AMARILLO, ruta_txt(f).c_str(), ruta_txt(carpeta_modelos()).c_str(), RESET);
    bool desde_ssd = false;
    std::string motivo;
    uint64_t tabla = 0;
    const Cuant * c = elegir_mirando(repo, cuants, e, disco_libre(dir), cuant, desde_ssd, motivo, tabla);
    if (c == nullptr) {
        std::printf("%s✗ %s%s\n   Available:", ROJO, motivo.c_str(), RESET);
        for (const auto & x : cuants) std::printf(" %s (%s)", x.nombre.c_str(), gb(x.bytes).c_str());
        std::printf("\n");
        return res;
    }
    std::printf("📦 %s%s%s · %s · %s%s%s (%s)\n", NEGRITA, ent->value("nombre", id).c_str(), RESET, repo.c_str(), CIAN,
                c->nombre.c_str(), RESET, gb(c->bytes).c_str());
    if (const uint64_t libre = disco_libre(dir); libre > 0 && c->falta() > libre) {
        std::printf("%s✗ No disk space: it needs %s and there are %s left.%s Free some, or choose another disk: %scece disk%s\n", ROJO,
                    gb(c->falta()).c_str(), gb(libre).c_str(), RESET, CIAN, RESET);
        return res;
    }
    std::printf("   %s%s%s\n", desde_ssd ? AMARILLO : TENUE, motivo.c_str(), RESET);
    {  // 💽 (un disco en FAT32 no admite archivos de más de 4 GB: mejor saberlo antes de bajarlo)
        const std::vector<Disco> discos = listar_discos(false);
        const Disco * d = disco_de(discos, carpeta_modelos());
        uint64_t mayor = 0;
        for (const auto & f : c->archivos) mayor = std::max(mayor, bytes_en(todos, f));
        if (d && d->archivos_4gb && mayor >= 4294967295ull) {
            std::printf("%s✗ %s is formatted as FAT32, where no file can be bigger than 4 GB, and this one has %s.%s Format it as exFAT or NTFS, or choose another disk: %scece disk%s\n", ROJO,
                        d->id.c_str(), gb(mayor).c_str(), RESET, CIAN, RESET);
            return res;
        }
    }
    auto base_de = [](const std::string & f) { return f.substr(f.rfind('/') == std::string::npos ? 0 : f.rfind('/') + 1); };
    const fs::path primero = dir / c->nombre / ruta(base_de(c->archivos[0]));
    if (!fs::exists(primero, ec) && !preguntar(fmt("Download %s to %s?", gb(c->bytes).c_str(), ruta_txt(dir).c_str()), a))
        return res;
    for (size_t i = 0; i < c->archivos.size(); ++i) {
        const std::string & f = c->archivos[i];
        const std::string base = base_de(f);
        if (c->archivos.size() > 1) std::printf("⬇️  part %zu of %zu: %s\n", i + 1, c->archivos.size(), base.c_str());
        else std::printf("⬇️  %s\n", base.c_str());
        if (!descargar(repo, f, dir / c->nombre / ruta(base), bytes_en(todos, f), err)) {
            std::printf("%s✗ %s%s\n", ROJO, err.c_str(), RESET);
            return res;
        }
    }
    // ⚡ Cabeza MTP aparte: pesa poco y hace que el modelo adivine varios tokens por paso.
    std::string mtp_local;
    if (const std::string mtp = elegir_mtp(todos, c->archivos[0]); !mtp.empty() && !a.tiene("--sin-mtp")) {
        const std::string base = base_de(mtp);
        std::printf("⬇️  %s %s(MTP head: speculative decoding)%s\n", base.c_str(), TENUE, RESET);
        if (descargar(repo, mtp, dir / c->nombre / ruta(base), bytes_en(todos, mtp), err)) mtp_local = ruta_txt(dir / c->nombre / ruta(base));
        else std::printf("   %s⚠ %s (the model works anyway, without the MTP head)%s\n", AMARILLO, err.c_str(), RESET);
    }

    // 👁 El proyector de imágenes, si el repo lo publica: así el modelo ve imágenes, archivos y la pantalla.
    if (!a.tiene("--sin-vision")) (void) bajar_mmproj(repo, todos, c->archivos[0], dir / c->nombre);

    // 📖 Lo lee y entiende qué necesita.
    const InfoModelo m = leer_gguf(primero);
    if (!m.ok) { std::printf("%s✗ %s%s\n", ROJO, m.error.c_str(), RESET); return res; }
    explicar_modelo(m, e);
    // ⚡ Su borrador DFlash-2, si alguien lo ha publicado: ik_llama.cpp y Magnitude escriben más rápido con él.
    if (!a.tiene("--sin-dflash") && !std::getenv("CECE_SIN_DFLASH") && borrador::instalado(m).empty()) {
        borrador::Pedido p;
        p.repo = repo;
        p.otro_nombre = ent->value("buscar", "").empty() ? ent->value("nombre", id) : ent->value("buscar", "");
        p.todos = &todos;
        std::string e2;
        const fs::path f = borrador::conseguir(m, p, e2);
        if (f.empty()) {
            std::printf("   %s⚡ No DFlash drafter: %s%s\n", TENUE, e2.c_str(), RESET);
            borrador::apuntar(m, "no_antes_de", (long long) std::time(nullptr) + (contiene(e2, "nobody") ? 7 * 86400 : 3600));
        } else std::printf("   %s⚡ Drafter ready: %s%s\n", TENUE, ruta_txt(f.filename()).c_str(), RESET);
    }
    std::string e_arch;
    const bool soportada = arquitectura_soportada(m, e_arch);
    if (!soportada && !arch_de_borrador(m.arch) && ik_servidor_disponible())
        std::printf("   %s🔀 %s → ik_llama.cpp will run it.%s\n", TENUE, e_arch.c_str(), RESET);
    else if (!soportada)
        std::printf("   %s⚠ %s%s\n", AMARILLO, e_arch.c_str(), RESET);

    cat = cargar_catalogo();
    if (json * x = buscar_entrada(cat, id)) {
        (*x)["instalado"] = {{"cuant", c->nombre}, {"archivo", ruta_txt(primero)}, {"bytes", m.bytes_total}, {"fecha", ahora()}};
        if (!mtp_local.empty()) (*x)["instalado"]["mtp"] = mtp_local;
        if (!m.mmproj.empty()) { (*x)["instalado"]["mmproj"] = ruta_txt(m.mmproj); (*x)["vision"] = true; }
        (*x)["analisis"] = {{"arquitectura", m.arch}, {"params_b", std::round(m.params_total / 1e8) / 10}, {"moe", m.es_moe()},
                            {"expertos", m.expertos}, {"expertos_por_token", m.expertos_usados},
                            {"activos_b", std::round(m.params_activos() / 1e8) / 10}, {"contexto", m.contexto_entrenado},
                            {"tabla_ssd_gb", std::round(m.bytes_tablas / 1e8) / 10}, {"soportado", soportada},
                            {"mtp", m.capas_mtp > 0 ? "dentro" : (m.mtp_aparte.empty() ? "no" : "aparte")}};
        if (x->value("tipo", "?") == "?")
            (*x)["tipo"] = m.es_moe() ? fmt("MoE %.0fB (%.1fB active)", m.params_total / 1e9, m.params_activos() / 1e9)
                                      : fmt("dense %.0fB", m.params_total / 1e9);
        guardar_catalogo(cat);
    }
    json cfg = cargar_config();
    if (!cfg.contains("modelo")) { cfg["modelo"] = id; guardar_config(cfg); }
    if (soportada && !g_parar.load()) {
        Plan p = planificar(m, e, opciones_motor(a));
        imprimir_plan(m, e, p);
    }
    if (!m.mmproj.empty())
        std::printf("%s👁 With vision:%s in the chat, %s/imagen PATH%s, %s/archivo PATH%s, %s/pantalla%s or %s/directo%s; in agent mode it sees the screen by itself.\n",
                    NEGRITA, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET);
    std::printf("\n%s✓ Installed.%s Chat with: %scece-local-ai-run chat %s%s\n", VERDE, RESET, CIAN, id.c_str(), RESET);
    res = {true, id, primero};
    return res;
}

// Ruta del modelo a partir de un nombre del catálogo o de un archivo.
// Los .gguf de un modelo en su carpeta Modelos/<id>/ (de un modelo partido, el primer trozo; sin cabezas MTP ni mmproj).
// mas_preciso: el de más bits (para comprimir); si no, el más reciente.
static fs::path gguf_en_carpeta(const std::string & id, bool mas_preciso) {
    fs::path mejor;
    double mejor_bits = -1;
    fs::file_time_type mejor_t{};
    if (id.empty()) return mejor;
    for (const fs::path & base : carpetas_modelos()) {  // 💽 (en cualquiera de los discos)
        std::error_code ec;
        const fs::path dir = base / ruta(id);
        if (!fs::is_directory(dir, ec)) continue;
        fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), fin;
        for (; !ec && it != fin; it.increment(ec)) {
            std::error_code e2;
            if (!it->is_regular_file(e2)) continue;
            const std::string n = minus(ruta_txt(it->path().filename()));
            if (!termina(n, ".gguf") || empieza(n, "mtp") || contiene(n, "-mtp-") || contiene(n, "mtp-only") || contiene(n, "mmproj")) continue;
            if (contiene(n, "-of-") && !contiene(n, "-00001-of-")) continue;
            if (mas_preciso) {
                const InfoModelo m = leer_gguf(it->path());
                if (!m.ok || m.solo_mtp) continue;
                const double b = bits_de_tipo(m.tipo_principal);
                if (b > mejor_bits) { mejor_bits = b; mejor = it->path(); }
            } else {
                const auto t = it->last_write_time(e2);
                if (mejor.empty() || t > mejor_t) { mejor_t = t; mejor = it->path(); }
            }
        }
        if (!mejor.empty() && !mas_preciso) return mejor;  // (primero, el disco elegido)
    }
    return mejor;
}

// Un modelo del catálogo sin instalar cuyo .gguf está en su carpeta (Modelos/<id>/, puesto a mano o descargado por
// fuera) queda instalado: así «modelos» lo marca con ✓ y «chat <id>» lo encuentra.  Devuelve si cambió algo.
static bool adoptar_de_carpetas(json & cat) {
    bool cambio = false;
    std::error_code ec;
    for (auto & m : cat["modelos"]) {
        if (m.contains("instalado") && fs::exists(ruta(m["instalado"].value("archivo", "")), ec)) continue;
        const fs::path p = gguf_en_carpeta(m.value("id", ""), false);
        if (p.empty()) continue;
        const InfoModelo info = leer_gguf(p);
        if (!info.ok || info.solo_mtp) continue;  // p. ej. una descarga partida a la que aún le faltan trozos
        m["instalado"] = {{"cuant", info.tipo_principal}, {"archivo", ruta_txt(p)}, {"bytes", info.bytes_total}, {"fecha", ahora()}};
        if (!info.mtp_aparte.empty()) m["instalado"]["mtp"] = ruta_txt(info.mtp_aparte);
        cambio = true;
    }
    return cambio;
}

static bool resolver_modelo(const std::string & nombre_in, fs::path & archivo, std::string & id, bool & existe_en_catalogo) {
    std::error_code ec;
    existe_en_catalogo = false;
    std::string nombre = nombre_in;
    if (nombre.empty()) nombre = cargar_config().value("modelo", "");
    if (nombre.empty()) {  // sin modelo por defecto: el primero instalado
        json cat = cargar_catalogo();  // (variable con nombre: el temporal no viviría lo bastante)
        if (adoptar_de_carpetas(cat)) guardar_catalogo(cat);
        for (const auto & x : cat["modelos"])
            if (x.contains("instalado")) { nombre = x.value("id", ""); break; }
    }
    if (nombre.empty()) return false;
    if (fs::exists(ruta(nombre), ec) && !fs::is_directory(ruta(nombre), ec)) {
        archivo = ruta(nombre);
        id = slug(nombre_suelto(archivo), 48);
        return true;
    }
    json cat = cargar_catalogo();
    const json * ent = buscar_entrada(cat, nombre);
    if (ent == nullptr && ruta(nombre).is_absolute()) nombre = nombre_suelto(ruta(nombre));  // (un chat de antes de moverlo de disco)
    if (ent == nullptr) {  // un .gguf que dejaste a mano en la carpeta Modelos
        const std::string n = normalizar(nombre);
        for (const auto & p : modelos_sueltos(cat))
            if (normalizar(nombre_suelto(p)) == n || normalizar(ruta_txt(p.stem())) == n) {
                archivo = p;
                id = slug(nombre_suelto(p), 48);
                return true;
            }
        return false;
    }
    existe_en_catalogo = true;
    id = (*ent)["id"];
    if (ent->contains("instalado")) {
        archivo = ruta((*ent)["instalado"].value("archivo", ""));
        if (fs::exists(archivo, ec)) return true;
    }
    // Sin instalar (o el archivo ya no está): un .gguf que dejaste en su carpeta, Modelos/<id>/, also vale.
    if (adoptar_de_carpetas(cat)) {
        guardar_catalogo(cat);
        if (const json * e2 = buscar_entrada(cat, id); e2 && e2->contains("instalado")) {
            archivo = ruta((*e2)["instalado"].value("archivo", ""));
            return fs::exists(archivo, ec);
        }
    }
    return false;
}

#include "elegir.hpp"

// ------------------------------------------------------------------ chat
static void mostrar_historial(const Chat & c, size_t ultimos = 6) {
    const size_t desde = c.mensajes.size() > ultimos ? c.mensajes.size() - ultimos : 0;
    if (desde > 0) std::printf("%s   … %zu earlier messages%s\n", TENUE, desde, RESET);
    for (size_t i = desde; i < c.mensajes.size(); ++i) {
        const auto & m = c.mensajes[i];
        if (m.rol == "user") std::printf("%syou ›%s %s\n", VERDE, RESET, m.texto.c_str());
        else std::printf("%sAI ›%s %s\n", MAGENTA, RESET, m.texto.c_str());
    }
}

static void ayuda_chat() {
    std::printf("%s  /new · /chats · /open N · /delete N · /system TEXT · /think LEVEL · /temp X · /plan · /quit   (also in Spanish: /nuevo, /salir…)\n"
                "  👁 /image PATH [question] · /video PATH [question] · /file PATH (text, code, PDF or folder) · /screen [question] · /live\n"
                "     (a fresh screenshot with each message) · /attachments [quitar] · or drag a file into the terminal\n"
                "  💭 /think low (1024) · medium (4096) · high (12000) · extra (20000) · max (56000) · xmax · no · N\n"
                "     · custom INPUT OUTPUT (tokens to read and to write)\n"
                "  🔌 /plugins (tools the AI can use; --no-plugins removes them)\n"
                "  🧠 /remember TEXT · /memory · /forget N|todo  (or type «remember that…» / «forget that…»)\n"
                "  🗜 /compact: summarize the old part now (it happens by itself when the chat almost doesn't fit in the context)\n"
                "  End a line with \\ to write several lines. Ctrl+C stops an answer; with no answer running,\n"
                "  it quits saving the chat and its context.%s\n",
                TENUE, RESET);
}

// ⚡ Contexto de cada chat (KV y estado del modelo): al continuarlo no hay que releer la conversación.
// 🧠 Mientras el programa está abierto se guarda en la RAM (cambiar de chat no escribe en el disco); al cerrar, todos van
// al disco, y al abrir el programa se leen de ahí.  En el disco solo los de los últimos 4 chats (cada uno puede ocupar
// cientos de MB).  Si un contexto no cabe en la RAM (más de un tercio de la libre), va al disco directamente.
static fs::path carpeta_contextos() { return carpeta_usuario() / "contexto"; }
static fs::path ruta_contexto(const std::string & chat_id, const std::string & huella) {
    return carpeta_contextos() / ruta(chat_id + "-" + huella + ".kv");
}
struct ContextoEnRam {
    std::vector<uint8_t> datos;
    uint64_t orden = 0;  // el más viejo es el primero en ir al disco si falta RAM
};
static std::map<fs::path, ContextoEnRam> & contextos_ram() {
    static std::map<fs::path, ContextoEnRam> m;
    return m;
}
static void podar_contextos(size_t quedan = 4) {
    std::error_code ec;
    std::vector<std::pair<fs::file_time_type, fs::path>> v;
    for (const auto & x : fs::directory_iterator(carpeta_contextos(), ec))
        if (x.is_regular_file(ec) && termina(ruta_txt(x.path().filename()), ".kv")) v.push_back({x.last_write_time(ec), x.path()});
    std::sort(v.begin(), v.end(), [](const auto & a, const auto & b) { return a.first > b.first; });
    for (size_t i = quedan; i < v.size(); ++i) {
        fs::remove(v[i].second, ec);
        fs::path mtp = v[i].second;
        mtp += ".mtp";
        fs::remove(mtp, ec);
    }
}
static void borrar_contextos(const std::string & chat_id) {
    if (chat_id.empty()) return;
    auto & ram = contextos_ram();
    for (auto it = ram.begin(); it != ram.end();)
        it = empieza(ruta_txt(it->first.filename()), chat_id + "-") ? ram.erase(it) : std::next(it);
    std::error_code ec;
    std::vector<fs::path> fuera;
    for (const auto & x : fs::directory_iterator(carpeta_contextos(), ec))
        if (empieza(ruta_txt(x.path().filename()), chat_id + "-")) fuera.push_back(x.path());
    for (const auto & f : fuera) fs::remove(f, ec);
}
// Lo que puede ocupar en la RAM un contexto guardado (un tercio de la libre, quitando lo que ya ocupan los otros).
static size_t ram_para_contextos() {
    uint64_t total = 0, libre = 0;
    leer_ram(total, libre);
    size_t ocupado = 0;
    for (const auto & [r, c] : contextos_ram()) ocupado += c.datos.size();
    const double tope = (double) libre / 3.0;
    return tope > (double) ocupado ? (size_t) (tope - (double) ocupado) : 0;
}
// Al cambiar de chat: a la RAM (si no cabe, al disco).
template <class M> static void guardar_contexto(M & motor, const Chat & chat) {
    if (chat.id.empty() || chat.mensajes.empty()) return;
    static uint64_t orden = 0;
    const fs::path r = ruta_contexto(chat.id, motor.huella_estado());
    contextos_ram().erase(r);
    ContextoEnRam c;
    if (motor.guardar_estado_ram(c.datos, ram_para_contextos())) {
        c.orden = ++orden;
        contextos_ram()[r] = std::move(c);
        return;
    }
    if (motor.guardar_estado(r)) podar_contextos();
}
// Al cerrar el programa: el chat abierto y todos los que esperan en la RAM, al disco.
template <class M> static void guardar_contextos_al_cerrar(M & motor, const Chat & chat) {
    auto & ram = contextos_ram();
    if (!chat.id.empty() && !chat.mensajes.empty()) {
        const fs::path r = ruta_contexto(chat.id, motor.huella_estado());
        ram.erase(r);
        motor.guardar_estado(r);
    }
    std::vector<std::pair<uint64_t, fs::path>> por_orden;
    for (const auto & [r, c] : ram) por_orden.push_back({c.orden, r});
    std::sort(por_orden.begin(), por_orden.end());  // del más viejo al más nuevo: el más nuevo queda con la fecha más nueva
    for (const auto & [o, r] : por_orden) escribir_binario(r, ram[r].datos);
    ram.clear();
    podar_contextos();
}
template <class M> static void recuperar_contexto(M & motor, const Chat & chat) {
    if (chat.id.empty()) return;
    const fs::path r = ruta_contexto(chat.id, motor.huella_estado());
    auto & ram = contextos_ram();
    if (auto it = ram.find(r); it != ram.end()) {
        const size_t n = motor.cargar_estado_ram(it->second.datos);
        ram.erase(it);  // ya lo tiene el motor: no hace falta tenerlo dos veces
        if (n > 0) {
            std::printf("%s⚡ Context resumed from RAM: %zu tokens that don't need rereading.%s\n", TENUE, n, RESET);
            return;
        }
    }
    const size_t n = motor.cargar_estado(r);
    if (n > 0) std::printf("%s⚡ Context resumed: %zu tokens that don't need rereading.%s\n", TENUE, n, RESET);
}

template <class M>
static int conversar(M & motor, const Args & a, const InfoModelo & m, const Equipo & e, Plan & plan, Chat & chat, const std::string & id);

// 💭 El nivel de razonamiento pedido: --sin-pensar, --pensar NIVEL y, si es personalizado, --entrada y --salida.
static NivelPensar nivel_pensar(const Args & a, bool avisar) {
    NivelPensar nivel;
    if (a.tiene("--sin-pensar")) {
        nivel.nombre = "no";
        return nivel;
    }
    if (a.tiene("--pensar")) {
        const std::string n = minus(a.str("--pensar"));
        if (NivelPensar::valido(n)) nivel.nombre = n;
        else if (avisar) std::printf("%s⚠ --think accepts %s; using high%s\n", AMARILLO, NivelPensar::kNiveles, RESET);
    }
    nivel.entrada = (int) std::max(0.0, a.num("--entrada", 0));
    nivel.salida = (int) std::max(0.0, a.num("--salida", 0));
    // --entrada / --salida solas ya piden el personalizado
    if (!a.tiene("--pensar") && (nivel.entrada > 0 || nivel.salida > 0)) nivel.nombre = "personalizado";
    if (nivel.personalizado() && (nivel.entrada <= 0 || nivel.salida <= 0)) {
        if (avisar)
            std::printf("%s⚠ --think custom needs --input N and --output N (tokens to read and to write); using "
                        "4096 and 12000%s\n", AMARILLO, RESET);
        if (nivel.entrada <= 0) nivel.entrada = 4096;
        if (nivel.salida <= 0) nivel.salida = 12000;
    }
    return nivel;
}

// --motor externo | cece | llama | auto.  Auto: externo si hay copia lista y sabe el modelo; si no, el propio; llama.cpp de respaldo.
static OpcionesExterno opciones_externo(const Args & a) {
    OpcionesExterno o = opciones_externo_entorno();
    if (a.tiene("--externo-dir")) o.dir = a.str("--externo-dir");
    if (a.tiene("--externo-config")) o.config = a.str("--externo-config");
    return o;
}
// 👁 ¿Ver imágenes en vez de escribir con el motor propio?  El motor propio aún no ve: un modelo con su proyector (mmproj)
// que el propio sabe ejecutar lo escribe el propio (ik_llama.cpp lee), sin ver.  «cece config vision si» (o --vision si)
// lo cambia: entonces lo calcula entero un motor que ve (Magnitude o ik_llama.cpp), más lento al escribir.
static bool vision_pedida(const std::string & v) { return v == "si" || v == "sí" || v == "yes" || v == "1" || v == "siempre"; }
static bool agente_con_vision(const Args & a, const InfoModelo & m) {
    return !m.mmproj.empty() && minus(a.str("--motor", "auto")) == "auto" && !a.tiene("--sin-vision") &&
           vision_pedida(minus(a.str("--vision", "auto")));
}

static bool usar_motor_externo(const Args & a, const InfoModelo & m) {
    const std::string q = a.tiene("--motor") ? minus(a.str("--motor")) : "auto";
    if (q != "auto" && q != "externo") return false;
    if (agente_con_vision(a, m)) return false;
    std::string por_que;
    if (!motor_externo_sabe(m)) {
        if (q == "externo") std::printf("%s⚠ The external engine can't run «%s»: going on with another engine.%s\n", AMARILLO, m.arch.c_str(), RESET);
        return false;
    }
    if (!externo_disponible(opciones_externo(a), &por_que)) {
        if (q == "externo") std::printf("%s⚠ External engine: %s → going on with another engine.%s\n", AMARILLO, por_que.c_str(), RESET);
        return false;
    }
    return true;
}

// 🔀 Dice quién lee el prompt con el motor propio.
static void contar_lector(const MotorCece & motor) {
    if (!motor.aviso_lectura().empty()) std::printf("   %s⚠ %s%s\n", AMARILLO, motor.aviso_lectura().c_str(), RESET);
    if (motor.modo_lectura() == "ik")
        std::printf("   %s🔀 Mixed engine: %s reads every prompt token and the own engine writes every answer token%s%s%s%s\n",
                    TENUE, motor.nombre_lector(), motor.nota_lectura().empty() ? "" : " (", motor.nota_lectura().c_str(),
                    motor.nota_lectura().empty() ? "" : ")", RESET);
    else if (motor.modo_lectura() == "cece" && !motor.nota_lectura().empty())
        std::printf("   %s🔀 The own engine reads and writes (%s)%s\n", TENUE, motor.nota_lectura().c_str(), RESET);
    else if (motor.modo_lectura() == "auto")
        std::printf("   %s🔀 Prompt reading: the faster one (%s or the own engine); the own engine writes%s\n", TENUE, motor.nombre_lector(), RESET);
    else if (motor.lectura_ya_medida())
        std::printf("   %s🔀 Prompt reading: the own engine (measured on this computer: %.0f tok/s against %.0f for %s)%s\n", TENUE,
                    motor.velocidad_lectura_cece(), motor.velocidad_lectura_llama(), motor.nombre_lector(), RESET);
}

// 🎯 Dice que va con precisión estricta (o que el valor no existe).
static void avisar_precision(const Args & a) {
    if (!a.tiene("--precision")) return;
    const std::string v = minus(a.str("--precision"));
    if (v == "estricta")
        std::printf("%s🎯 Strict precision: K/V memory in 16 bits%s (the exact same text as llama.cpp: --engine llama)%s\n", TENUE,
                    minus(a.str("--kv", "auto")) == "q8" ? " · --kv q8 isn't used" : "", RESET);
    else if (v != "normal")
        std::printf("%s⚠ --precision %s doesn't exist (normal or strict): using normal.%s\n", AMARILLO, v.c_str(), RESET);
}

// ⚡ ¿Lo ejecuta ik_llama.cpp entero (su servidor)?  --motor ik lo pide; con los demás (auto, mixto, cece, magnitude), va con
// lo que el motor propio aún no sabe ejecutar (o con visión), antes que llama.cpp.  llama.cpp queda de respaldo (y para
// --precision estricta).
static bool usar_motor_ik(const Args & a, const InfoModelo & m, bool avisar = true) {
    const std::string q = minus(a.str("--motor", "auto"));
    if (q == "llama" || q == "llama.cpp") return false;
    const bool pedido = q == "ik" || q == "ik_llama.cpp" || q == "ik_llama";
    std::string por_que;
    if (!ik_servidor_disponible(&por_que)) {
        if (pedido && avisar) std::printf("%s⚠ ik_llama.cpp: %s → going on with another engine.%s\n", AMARILLO, por_que.c_str(), RESET);
        return false;
    }
    if (pedido) return true;
    return !motor_cece_sabe(m) || agente_con_vision(a, m);
}

// 🌋 ¿Lo ejecuta Magnitude (gráfica + RAM + SSD)?  --motor magnitude lo pide; en auto, va antes que ik_llama.cpp con lo que
// el motor propio no sabe ejecutar, con los modelos que traen tabla Engram (la deja en el SSD como diccionario) y con
// visión, siempre que Magnitude sepa esa arquitectura.
// 🌋 --motor magnitude: el modo Magnitude, con los tres motores.  Magnitude ejecuta lo que no cabe en la memoria rápida
// (gráfica + RAM: él reparte el modelo entre la gráfica, la RAM y el SSD), lo que trae tabla Engram, lo que el propio aún
// no sabe y la visión; si cabe, ik_llama.cpp lee el prompt y el motor propio escribe.  --motor magnitude-solo: solo él.
static bool magnitude_solo(const Args & a) {
    const std::string q = minus(a.str("--motor", "auto"));
    return q == "magnitude-solo" || q == "solo-magnitude" || q == "magnitude-only";
}
static bool pide_magnitude(const Args & a) {
    const std::string q = minus(a.str("--motor", "auto"));
    return q == "magnitude" || q == "mag" || q == "magnitud" || magnitude_solo(a);
}
inline uint64_t g_vram_libre = 0;  // (la gráfica libre del equipo detectado, para el modo Magnitude)
// Se pregunta varias veces al abrir un modelo: la misma respuesta para todas, aunque la RAM libre baile entre medias.
inline std::mutex g_mu_sitio;
inline std::map<std::string, bool> g_sitio;
inline bool g_hay_gpu = false;
inline Equipo g_equipo_sitio;
static void medir_sitio_otra_vez(const Equipo & e) {  // (al abrir cada modelo)
    std::lock_guard<std::mutex> l(g_mu_sitio);
    g_equipo_sitio = e;
    g_vram_libre = e.memoria_unificada ? 0 : e.vram_libre();
    g_hay_gpu = !e.gpus.empty() || std::getenv("CECE_PRUEBA_SIN_SITIO");
    g_sitio.clear();
}
// ¿Cabe entero (sin la tabla Engram) en la memoria rápida libre (gráfica + RAM), con un 10 % de margen?  Con «por» = 1,7: ¿cabe al menos el 60 %?
static bool cabe_en_memoria_rapida(const InfoModelo & m, double por = 1.0) {
    if (std::getenv("CECE_PRUEBA_SIN_SITIO")) return false;  // (solo pruebas: como si no cupiera)
    const std::string clave = (m.archivos.empty() ? m.nombre : ruta_txt(m.archivos[0])) + (por > 1.0 ? "|" + std::to_string((int) (por * 10)) : "");
    std::lock_guard<std::mutex> l(g_mu_sitio);
    if (const auto it = g_sitio.find(clave); it != g_sitio.end()) return it->second;
    uint64_t total = 0, libre = 0;
    leer_ram(total, libre);
    if (libre == 0) return true;  // (no se sabe: como si cupiera)
    const bool cabe = (double) (m.bytes_total - m.bytes_tablas) <= ((double) libre + (double) g_vram_libre) * 0.9 * por;
    g_sitio[clave] = cabe;
    return cabe;
}
// 🌋 El modo Magnitude se activa solo: si el modelo no cabe en la gráfica y la RAM, lo ejecuta Magnitude, con cualquier motor
// elegido que no sea «cece», «llama» o uno externo.  Magnitude trae los expertos del SSD con una gráfica; los pesos densos (y,
// sin gráfica, todo) los necesita en la memoria.  Con lo demás siguen el motor propio (guarda en la RAM los expertos más
// usados y lee del SSD los otros) e ik_llama.cpp (con mmap).  «cece settings magnitude no» lo apaga.
static bool magnitude_por_sitio(const Args & a, const InfoModelo & m, bool avisar = false) {
    const std::string q = minus(a.str("--motor", "auto"));
    const bool vale = q == "auto" || q == "mixto" || q == "ik" || q == "ik_llama.cpp" || q == "ik_llama" || (pide_magnitude(a) && !magnitude_solo(a));
    if (!vale || minus(a.str("--magnitude", "auto")) == "no" || cabe_en_memoria_rapida(m)) return false;
    const std::string pide = gb(m.bytes_total - m.bytes_tablas);
    std::string por_que;
    if (!magnitude_sabe(m.arch)) por_que = "Cece Gigant Model Motor can't run «" + m.arch + "» yet";
    else if (!m.es_moe() && !m.engram) por_que = "Cece Gigant Model Motor needs this kind of model (without experts) whole in memory";
    else if (!g_hay_gpu) por_que = "without a graphics card Cece Gigant Model Motor needs it whole in RAM";
    else magnitude_disponible(&por_que);
    if (!por_que.empty()) {
        const bool propio = motor_cece_sabe(m) && q.rfind("ik", 0) != 0;
        if (avisar)
            std::printf("%s🌋 The model (%s) doesn't fit in the free GPU + RAM and %s → %s, reading from the SSD what doesn't fit.%s\n", TENUE, pide.c_str(),
                        por_que.c_str(), !propio ? "ik_llama.cpp" : "ik_llama.cpp reads the prompt and the own engine writes", RESET);
        return false;
    }
    if (avisar)
        std::printf("%s🌋 The model (%s) doesn't fit in the free GPU + RAM → Cece Gigant Model Motor mode: it splits it across GPU, RAM and SSD.%s\n", TENUE,
                    pide.c_str(), RESET);
    return true;
}
static OpcionesMagnitude opciones_magnitude(const Args & a);
// Tras magnitude_por_sitio (que dijo que no): ¿es porque el modelo no cabe ni con Magnitude?  (Ya se dijo por qué: que no se intente después.)
static bool no_cabe_ni_con_magnitude(const Args & a, const InfoModelo & m) {
    const std::string q = minus(a.str("--motor", "auto"));
    return !magnitude_solo(a) && (q == "auto" || pide_magnitude(a)) && minus(a.str("--magnitude", "auto")) != "no" && !cabe_en_memoria_rapida(m);
}
// Lo que este modelo tiene que tener siempre en la gráfica no cabe en ella, y hay otro motor que lo reparte: por qué, o vacío.
static std::string magnitude_no_cabe(const Args & a, const InfoModelo & m) {
    if (!opciones_magnitude(a).gpu || !ik_servidor_disponible()) return "";
    std::lock_guard<std::mutex> l(g_mu_sitio);
    return MotorMagnitude::no_cabe(m, g_equipo_sitio);
}
static bool usar_motor_magnitude(const Args & a, const InfoModelo & m, bool avisar = true) {
    if (magnitude_por_sitio(a, m)) return true;
    const std::string q = minus(a.str("--motor", "auto"));
    if (q != "auto" && !pide_magnitude(a)) return false;
    if (minus(a.str("--magnitude", "auto")) == "no") return false;
    std::string por_que;
    if (!magnitude_disponible(&por_que)) {
        if (q != "auto" && avisar) std::printf("%s⚠ Cece Gigant Model Motor: %s → going on with another engine.%s\n", AMARILLO, por_que.c_str(), RESET);
        return false;
    }
    if (!magnitude_sabe(m.arch)) {
        if (q != "auto" && avisar)
            std::printf("%s⚠ Cece Gigant Model Motor can't run «%s» yet → going on with another engine.%s\n", AMARILLO, m.arch.c_str(), RESET);
        return false;
    }
    if (magnitude_solo(a)) return true;
    const bool lo_necesita = !motor_cece_sabe(m) || m.engram || agente_con_vision(a, m);
    return lo_necesita;  // (y si no cabe: magnitude_por_sitio, arriba)
}

// 🏁 Cece Gigant Model Motor tiene dos formas de trabajar: ¿con cuál va este modelo?  Con la rápida, Fast Motor (true), un MoE que sabe, que cabe en
// la gráfica y la RAM juntas (o casi: los expertos se usan muy desigual, y los que casi nunca se usan pueden venir del SSD) pero no en la
// gráfica sola, con una gráfica dedicada con Vulkan.  La primera vez se prueba; desde entonces,
// solo si es lo más rápido que se ha medido aquí con ese modelo (velocidades.hpp).  Vale en auto y con --motor gigant (y gigant-only);
// «cece settings fast-motor no» lo apaga, y «cece settings gigant no», todo Gigant.
// --motor gigant-fast es otra cosa: el modo Cece Gigant Model Fast Motor, él y nada más.  Si no puede con un modelo, lo dice y no sigue otro.
static bool pide_fast(const Args & a) { return minus(a.str("--motor", "auto")) == "gigant-fast"; }
inline thread_local std::string g_por_que_fast;  // por qué no ha podido con el último modelo
static std::string solo_fast(const InfoModelo & m) {
    const std::string cual = m.archivos.empty() ? std::string("this model") : "«" + ruta_txt(m.archivos[0].stem()) + "»";
    return std::string(kNombreFast) + " can't open " + cual + ": " + (g_por_que_fast.empty() ? std::string("it didn't start") : g_por_que_fast) +
           ". With this engine mode nothing else runs it: choose another one in Settings → Engine (--engine gigant picks by itself)";
}
static uint32_t contexto_fast(const Args & a) { return (uint32_t) std::max(8192.0, a.num("--contexto", 8192)); }
static bool usar_motor_fast(const Args & a, const InfoModelo & m, bool avisar = true) {
    const bool pedido = pide_fast(a);
    if (!pedido && ((minus(a.str("--motor", "auto")) != "auto" && !pide_magnitude(a)) || minus(a.str("--fast-motor", "auto")) == "no" || minus(a.str("--magnitude", "auto")) == "no")) return false;
    std::string por_que;
    Equipo e;
    { std::lock_guard<std::mutex> l(g_mu_sitio); e = g_equipo_sitio; }
    if (a.tiene("--cpu") && !MotorFast::de_prueba()) por_que = "it needs the graphics card";
    else if (!fast_sabe(m)) por_que = m.es_moe() ? "it can't run «" + m.arch + "» yet" : "it only makes sense with MoE models (this one has no experts)";
    else if (!m.mmproj.empty() && !a.tiene("--sin-vision") && minus(a.str("--vision", "auto")) == "siempre") por_que = "it can't see images yet";  // 👁 (hay una que mirar)
    else if (por_que = MotorFast::no_aqui(m, e, contexto_fast(a)); por_que.empty()) (void) fast_disponible(&por_que);
    if (pedido) {
        g_por_que_fast = por_que;
        return por_que.empty();
    }
    if (!por_que.empty() || !MotorFast::no_puede(m, e).empty() || agente_con_vision(a, m) || a.num("--paralelo", 1) > 1) return false;
    if (const Gpu * g = MotorFast::grafica(e); g && (double) (m.bytes_total - m.bytes_tablas) * 1.05 + 1.5e9 < (double) g->libre) return false;  // (cabe entero)
    if (MotorFast::con_integrada(e)) return true;  // 🔋 (lo que se midió fue con la dedicada: aquí no vale para comparar)
    std::string otro;
    const double mio = velocidad::de(m, "fast");
    const double suyo = magnitude_solo(a) ? velocidad::de(m, otro = "magnitude") : velocidad::mejor(m, "fast", &otro);
    if (mio > 0 && suyo > mio * 1.05) {
        const std::string cual = otro == "magnitude" ? "Cece Gigant's other way (GPU + RAM + SSD)" : otro == "ik" ? "ik_llama.cpp" : otro == "cece" ? "the own engine" : otro;
        if (avisar) std::printf("%s🏁 With Cece Gigant Model Fast Motor this model wrote at %.1f tok/s here, and with %s at %.1f: using that.%s\n", TENUE, mio, cual.c_str(), suyo, RESET);
        return false;
    }
    // Sin medir aún: si cabe al menos el 60 %.  Si aquí ya es el más rápido, también con menos RAM libre (lee del SSD lo que falte, y a la
    // otra forma de Gigant le hacen falta varios GB libres solo para abrirse).
    return cabe_en_memoria_rapida(m, mio > 0 ? 3.0 : 1.7);
}
static bool cargar_fast(MotorFast & motor, const Args & a, const InfoModelo & m, const Equipo & e, const Plan & plan) {
    OpcionesFast o;
    o.exacto = minus(a.str("--precision", "normal")) == "estricta";
    o.especulativa = !a.tiene("--sin-especulativa") && !a.tiene("--sin-dflash") && minus(a.str("--especulativa", "auto")) != "no";
    o.recordar = minus(a.str("--recordar-leido", "auto")) != "no";
    if (!o.recordar) { std::error_code ec; fs::remove_all(carpeta_leido(), ec); }
    std::string err;
    std::printf("\n%s🏁 %s:%s starting its server on this computer (the most used experts go in the graphics card, %s)…\n", NEGRITA, kNombreFast, RESET,
                cabe_en_memoria_rapida(m) ? "the rest stay in RAM" : "then the RAM, and the ones hardly ever used stay on the SSD");
    if (MotorFast::con_integrada(e))
        std::printf("   %s🔋 Your dedicated graphics card is off, so it uses the %s: much slower. With the other one on, open the model again.%s\n", AMARILLO, nombre_gpu(*MotorFast::grafica(e)).c_str(), RESET);
    else if (e.gpus_a_mano)
        for (const auto & g : e.gpus)
            if (g.integrada) std::printf("   %s🎮 Without the %s: it uses the same RAM as the processor, so here it adds nothing%s\n", TENUE, nombre_gpu(g).c_str(), RESET);
    if (motor.cargar(m, plan, e, err, o)) {
        std::printf("   %s%s%s\n", TENUE, motor.descripcion().c_str(), RESET);
        if (!o.exacto)
            std::printf("   %s🏁 To go faster, when two experts are almost tied it picks the one already in the graphics card: the text can change a little (exact: --precision strict)%s\n", TENUE, RESET);
        if (a.tiene("--temp")) { motor.muestreo.temp = (float) a.num("--temp", 0.7); motor.muestreo.temp_usuario = true; motor.rehacer_muestreo(); }
        return true;
    }
    g_por_que_fast = err;
    if (const std::string de_mas = std::string(kNombreFast) + " couldn't load the model: "; empieza(err, de_mas)) g_por_que_fast = err.substr(de_mas.size());
    if (!pide_fast(a)) std::printf("%s⚠ %s → going on with another engine%s\n", AMARILLO, err.c_str(), RESET);
    return false;
}
// (no pudo: los demás motores, como siempre)
static void sin_fast(Args & a) { a.v["--fast-motor"] = "no"; }

// ⚡ El borrador DFlash-2 de este modelo: si no está, se busca y se baja (una vez).  `pedido`: lo pidió el usuario (se busca
// aunque ya se hubiera buscado y aunque pese más).
static fs::path asegurar_borrador(const Args & a, const InfoModelo & m, bool pedido, std::string & err) {
    if (const fs::path ya = borrador::instalado(m); !ya.empty()) return ya;
    std::string repo, nombre;
    const json cat = cargar_catalogo();
    for (const auto & x : cat["modelos"])
        if (x.contains("instalado") && x["instalado"].is_object() && ruta(x["instalado"].value("archivo", "")) == m.archivos.at(0)) {
            repo = x.value("repo", "");
            nombre = x.value("buscar", "").empty() ? x.value("nombre", "") : x.value("buscar", "");
        }
    const long long hoy = (long long) std::time(nullptr);
    if (!pedido) {
        if (a.tiene("--sin-dflash") || a.tiene("--sin-especulativa") || minus(a.str("--especulativa", "auto")) == "no" || std::getenv("CECE_SIN_DFLASH")) return {};
        if (repo.empty()) return {};  // (un .gguf suelto: solo si se pide con «dflash»)
        if (hoy < borrador::leer_nota(m).value("no_antes_de", 0LL)) return {};
    }
    borrador::Pedido p;
    p.repo = repo;
    p.otro_nombre = nombre;
    p.insistir = pedido;
    if (!pedido) p.max_bytes = 1ull << 30;
    p.contar = [](const std::string & t) { if (g_al_cargar) g_al_cargar(t); };
    const fs::path f = borrador::conseguir(m, p, err);
    // (si nadie lo ha publicado, se vuelve a mirar en una semana; si falló la red, en una hora)
    if (f.empty()) borrador::apuntar(m, "no_antes_de", hoy + (contiene(err, "nobody") ? 7 * 86400 : 3600));
    return f;
}

static int cmd_dflash(const Args & a) {
    fs::path archivo;
    std::string id, err;
    bool en_cat = false;
    if (!resolver_modelo(a.sueltos.empty() ? "" : a.sueltos[0], archivo, id, en_cat)) {
        std::printf("%s✗ I can't find that model. Installed ones: cece-local-ai-run models%s\n", ROJO, RESET);
        return 1;
    }
    const InfoModelo m = leer_gguf(archivo);
    if (!m.ok) { std::printf("%s✗ %s%s\n", ROJO, m.error.c_str(), RESET); return 1; }
    std::printf("⚡ DFlash-2 for %s%s%s…\n", NEGRITA, id.c_str(), RESET);
    // 🏁 Fast Motor usa el suyo, en otro formato (solo existe para Qwen4 35B A3B).
    if (turbo::vale(m) && fast_disponible() && !turbo::puesto()) {
        std::error_code ec;
        fs::create_directories(turbo::carpeta(), ec);
        std::string e1;
        std::printf("⬇️  Turbo drafter for Cece Gigant Model Fast Motor %s(%s · %s, only once)%s\n", TENUE, turbo::kRepo, gb(turbo::kBytes).c_str(), RESET);
        if (descargar(turbo::kRepo, "config.json", turbo::carpeta() / "config.json", 0, e1) &&
            descargar(turbo::kRepo, "model.safetensors", turbo::carpeta() / "model.safetensors", turbo::kBytes, e1))
            std::printf("%s✓ Turbo drafter ready%s · it's used the next time the model opens.\n", VERDE, RESET);
        else std::printf("%s⚠ The Turbo drafter: %s%s\n", AMARILLO, e1.c_str(), RESET);
    }
    const fs::path f = asegurar_borrador(a, m, true, err);
    if (f.empty()) { std::printf("%s✗ %s%s\n", AMARILLO, err.c_str(), RESET); return 1; }
    borrador::apuntar(m, "lento", false);
    borrador::apuntar(m, "siempre", true);  // (lo pidió: también donde la gráfica va justa)
    std::printf("%s✓ %s%s · it's used by ik_llama.cpp and Cece Gigant Model Motor the next time the model opens.\n", VERDE, ruta_txt(f.filename()).c_str(), RESET);
    return 0;
}

static OpcionesMagnitude opciones_magnitude(const Args & a) {
    OpcionesMagnitude o;
    o.vision_obligada = minus(a.str("--vision", "auto")) == "siempre";
    o.vision = !a.tiene("--sin-vision") && minus(a.str("--vision", "auto")) != "no";
    o.especulativa = !a.tiene("--sin-especulativa") && minus(a.str("--especulativa", "auto")) != "no";
    o.gpu = !a.tiene("--cpu");  // (con «--gpu none» no hay ninguna que usar)
    return o;
}

static OpcionesIk opciones_ik(const Args & a) {
    OpcionesIk o;
    o.vision_obligada = minus(a.str("--vision", "auto")) == "siempre";
    o.vision = !a.tiene("--sin-vision") && minus(a.str("--vision", "auto")) != "no";
    o.especulativa = !a.tiene("--sin-especulativa") && minus(a.str("--especulativa", "auto")) != "no";
    o.gpu = !a.tiene("--cpu");  // (con «--gpu none» no hay ninguna que usar)
    return o;
}

// ¿Lo va a ejecutar el motor propio?  Sin avisar de nada: solo para no medir con llama.cpp lo que no va a usar.
static bool previsto_propio(const Args & a, const InfoModelo & m) {
    if (usar_motor_fast(a, m, false) || usar_motor_magnitude(a, m, false) || usar_motor_ik(a, m, false)) return true;  // (se reparten la memoria ellos solos)
    if (agente_con_vision(a, m)) return false;
    const std::string q = a.tiene("--motor") ? minus(a.str("--motor")) : "auto";
    if (q != "auto" && q != "cece" && q != "mixto" && !pide_magnitude(a)) return false;
    if (!motor_cece_sabe(m)) return false;
    if (q == "auto" && motor_externo_sabe(m) && externo_disponible(opciones_externo(a))) return false;
    return true;
}

// Planifica; si lo va a ejecutar el motor propio, sin medir con llama.cpp (ver g_sin_medir_llama).
static Plan planificar_para(const Args & a, const InfoModelo & m, const Equipo & e, const Opciones & o, bool & sin_medir) {
    sin_medir = previsto_propio(a, m);
    g_sin_medir_llama = sin_medir;
    Opciones x = o;
    x.kv_doble = sin_medir && o.kv == "f16";
    Plan p = planificar(m, e, x);
    g_sin_medir_llama = false;
    return p;
}

// Quién lo ejecuta si no es el motor propio (para los avisos).
static const char * nombre_motor_local(const Args & a, const InfoModelo & m) {
    if (magnitude_disponible() && magnitude_sabe(m.arch) && minus(a.str("--magnitude", "auto")) != "no")
        return "Cece Gigant Model Motor (GPU + RAM + SSD)";
    return ik_servidor_disponible() ? "ik_llama.cpp (reads and writes)" : "llama.cpp";
}

// --motor cece | llama | auto (auto: el propio si sabe ejecutar esa arquitectura).
static bool usar_motor_cece(const Args & a, const InfoModelo & m) {
    const std::string q = a.tiene("--motor") ? minus(a.str("--motor")) : "auto";
    if (q == "llama" || q == "llama.cpp" || q == "ik" || q == "ik_llama.cpp" || q == "ik_llama" || magnitude_solo(a)) return false;
    if (magnitude_por_sitio(a, m)) return false;  // (ya se dijo al cargarlo)
    if (pide_magnitude(a) && usar_motor_magnitude(a, m, false)) {
        if (magnitude_no_cabe(a, m).empty())  // (si no, cargar_magnitude dice por qué)
            std::printf("%s🌋 Cece Gigant Model Motor mode: %s → Cece Gigant Model Motor runs it (GPU + RAM + SSD).%s\n", TENUE,
                        m.engram ? "has an Engram table" : !motor_cece_sabe(m) ? "the own engine can't run it yet"
                                                        : "with vision",
                        RESET);
        return false;
    }
    if (q == "auto" && m.engram && motor_cece_sabe(m) && usar_motor_magnitude(a, m, false)) {
        std::printf("%s📖 It has an Engram table (%s): Cece Gigant Model Motor runs it, keeping the table on the SSD and reading it like a dictionary.%s\n", TENUE,
                    gb(m.bytes_tablas).c_str(), RESET);
        return false;
    }
    if (agente_con_vision(a, m)) {
        std::printf("%s👁 With vision (%s, vision si): %s computes it, which sees images and the screen (vision auto: the own engine writes, without seeing).%s\n",
                    TENUE, ruta_txt(m.mmproj.filename()).c_str(), nombre_motor_local(a, m), RESET);
        return false;
    }
    const bool sabe = motor_cece_sabe(m);
    if (sabe && !m.mmproj.empty() && !a.tiene("--sin-vision") && minus(a.str("--vision", "auto")) == "auto")
        std::printf("%s👁 It has vision (%s), but the own engine writes and can't see images yet (cece settings vision si: see, slower).%s\n",
                    TENUE, ruta_txt(m.mmproj.filename()).c_str(), RESET);
    if (pide_magnitude(a) && sabe && cabe_en_memoria_rapida(m))
        std::printf("%s🌋 Cece Gigant Model Motor mode: it fits in fast memory → ik_llama.cpp reads the prompt and the own engine writes.%s\n", TENUE, RESET);
    if ((q == "cece" || q == "mixto" || pide_magnitude(a)) && !sabe)
        std::printf("%s⚠ The own engine can't run «%s» yet: using %s.%s\n", AMARILLO, m.arch.c_str(), nombre_motor_local(a, m), RESET);
    else if (q == "auto" && !sabe)
        std::printf("%s🔀 The own engine can't run «%s» yet: %s runs it.%s\n", TENUE, m.arch.c_str(), nombre_motor_local(a, m), RESET);
    return sabe;
}

// llama.cpp no puede abrir el modelo (arquitectura o tokenizador más nuevos que su versión: Qwen4, por ejemplo): si está
// ik_llama.cpp, lo ejecuta él.  false: ninguno puede (y `err` dice por qué).
static bool abrible(Args & a, const InfoModelo & m, std::string & err, bool avisar = true) {
    if (arquitectura_soportada(m, err)) return true;
    if (arch_de_borrador(m.arch)) return false;
    if (pide_fast(a)) {  // 🏁 (él y nada más: si no puede, lo dice él)
        err.clear();
        return true;
    }
    const std::string q = minus(a.str("--motor", "auto"));
    if (q == "llama" || q == "llama.cpp") return false;
    if (pide_magnitude(a) || (q == "auto" && magnitude_disponible() && magnitude_sabe(m.arch) && minus(a.str("--magnitude", "auto")) != "no")) {
        if (!magnitude_disponible() || !magnitude_sabe(m.arch)) return false;
        if (const std::string por = magnitude_no_cabe(a, m); !por.empty()) {  // (directo al que puede, y dicho una vez)
            if (avisar) std::printf("%s🔀 %s. %s → ik_llama.cpp runs it, split between the graphics card and the RAM.%s\n", TENUE, err.c_str(), por.c_str(), RESET);
            a.v["--motor"] = "ik";
            a.v["--magnitude"] = "no";
            err.clear();
            return true;
        }
        if (avisar) std::printf("%s🔀 %s → Cece Gigant Model Motor runs it%s.%s\n", TENUE, err.c_str(), ik_servidor_disponible() ? " (or ik_llama.cpp if it can't)" : "", RESET);
        a.v["--motor"] = "magnitude-solo";
        err.clear();
        return true;
    }
    if (!ik_servidor_disponible()) return false;
    if (avisar) std::printf("%s🔀 %s → ik_llama.cpp runs it.%s\n", TENUE, err.c_str(), RESET);
    a.v["--motor"] = "ik";
    err.clear();
    return true;
}

// ⚡ Carga con ik_llama.cpp.  false: no pudo (y dice por qué); sigue llama.cpp.
static bool cargar_ik(MotorIk & motor, const Args & a, const InfoModelo & m, const Equipo & e, const Plan & plan) {
    std::string err;
    if (const std::string por = MotorIk::no_puede(m); !por.empty()) {
        std::printf("%s   (ik_llama.cpp can't run this model yet: %s)%s\n", TENUE, por.c_str(), RESET);
        return false;
    }
    std::printf("\n%s⚡ ik_llama.cpp:%s starting its server on this computer (it reads and writes the whole model)…\n", NEGRITA, RESET);
    { std::string nada; (void) asegurar_borrador(a, m, false, nada); }
    OpcionesIk o = opciones_ik(a);
    o.magnitude = !magnitude_solo(a) && magnitude_sabe(m.arch) && magnitude_no_cabe(a, m).empty();
    if (motor.cargar(m, plan, e, err, o)) {
        motor.medir_para(m);
        std::printf("   %s%s%s\n", TENUE, motor.descripcion().c_str(), RESET);
        if (!motor.aviso_gpu().empty()) std::printf("   %s💡 %s%s\n", AMARILLO, motor.aviso_gpu().c_str(), RESET);
        if (a.tiene("--temp")) { motor.muestreo.temp = (float) a.num("--temp", 0.7); motor.muestreo.temp_usuario = true; motor.rehacer_muestreo(); }
        return true;
    }
    std::printf("%s⚠ %s → going on with llama.cpp%s\n", AMARILLO, err.c_str(), RESET);
    return false;
}

// 🌋 Carga con Magnitude.  false: no pudo (y dice por qué); sigue ik_llama.cpp o llama.cpp.
static bool cargar_magnitude(MotorMagnitude & motor, const Args & a, const InfoModelo & m, const Equipo & e, const Plan & plan) {
    std::string err;
    if (const std::string por = MotorMagnitude::no_puede(m); !por.empty()) {
        std::printf("%s   (Cece Gigant Model Motor can't run this model yet: %s)%s\n", TENUE, por.c_str(), RESET);
        return false;
    }
    if (const std::string por = magnitude_no_cabe(a, m); !por.empty()) {
        std::printf("%s🌋 %s → another engine splits it between the graphics card and the RAM.%s\n", TENUE, por.c_str(), RESET);
        return false;
    }
    std::printf("\n%s🌋 Cece Gigant Model Motor:%s starting its server on this computer (it splits the model across GPU, RAM and SSD)…\n", NEGRITA, RESET);
    { std::string nada; (void) asegurar_borrador(a, m, false, nada); }
    if (motor.cargar(m, plan, e, err, opciones_magnitude(a))) {
        motor.medir_para(m);
        std::printf("   %s%s%s\n", TENUE, motor.descripcion().c_str(), RESET);
        if (a.tiene("--temp")) { motor.muestreo.temp = (float) a.num("--temp", 0.7); motor.muestreo.temp_usuario = true; motor.rehacer_muestreo(); }
        return true;
    }
    std::printf("%s⚠ %s → going on with another engine%s\n", AMARILLO, err.c_str(), RESET);
    return false;
}

// Después de Magnitude (que no pudo o no sabe), ¿ik_llama.cpp?  Si se pidió Magnitude a mano, ik va de respaldo.
static bool ik_tras_magnitude(const Args & a, const InfoModelo & m) {
    if (!ik_servidor_disponible()) return false;
    return pide_magnitude(a) || m.engram || usar_motor_ik(a, m, false);
}

// Tira lo que ya estuviera tecleado (para preguntas de seguridad).
static void vaciar_teclado() {
#if defined(_WIN32)
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    DWORD modo = 0;
    if (GetConsoleMode(h, &modo)) FlushConsoleInputBuffer(h);
#else
    if (isatty(0)) tcflush(0, TCIFLUSH);
#endif
}
// Sin caracteres de control: una orden no puede tapar en la terminal lo que hace de verdad.
static std::string visible(const std::string & s) {
    std::string r;
    for (char c : s) r += ((unsigned char) c < 32 && c != '\n') || c == 127 ? '?' : c;
    return r;
}

// 🛡️ «permissions admin»: el permiso de administrador se pide una vez, al empezar.  Windows: Cece se vuelve a abrir como
// administrador en otra ventana (con el aviso de siempre, el UAC).  Linux y macOS: la contraseña de sudo, que se mantiene
// viva mientras dura la sesión.  Devuelve: 0 seguir aquí · 1 ya sigue en la otra ventana · 2 no se dio el permiso.
[[maybe_unused]] static int pedir_administrador(const std::vector<std::string> & orden) {
    if (es_administrador()) return 0;
#if defined(_WIN32)
    std::printf("%s🛡️  Administrator mode: accept the Windows prompt (once per session)…%s\n", AMARILLO, RESET);
    std::fflush(stdout);
    std::wstring args;
    for (size_t i = 1; i < orden.size(); ++i) args += (args.empty() ? L"" : L" ") + citar(wide_de(orden[i]));
    // (si el administrador es otra cuenta, que use los modelos y los ajustes de esta)
    args += L" --datos-de " + citar(carpeta_datos().wstring());
    wchar_t exe[32768];
    const DWORD n = GetModuleFileNameW(nullptr, exe, 32768);
    if (n == 0 || n >= 32768) return 2;
    const std::wstring dir = fs::current_path().wstring();
    SHELLEXECUTEINFOW si{};
    si.cbSize = sizeof si;
    si.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    si.lpVerb = L"runas";
    si.lpFile = exe;
    si.lpParameters = args.c_str();
    si.lpDirectory = dir.c_str();
    si.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&si) ? 1 : 2;
#else
    (void) orden;
    if (!equipo::hay_programa("sudo") || !isatty(0)) return 2;
    std::printf("%s🛡️  Administrator mode: your password, once per session (Cece doesn't see it)…%s\n", AMARILLO, RESET);
    std::fflush(stdout);
    if (ejecutar({"sudo", "-v"}) != 0) return 2;
    std::thread([] {  // (la contraseña caduca a los pocos minutos: se renueva mientras Cece siga abierto)
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(60));
            if (ejecutar({"sudo", "-n", "-v"}) != 0) return;
        }
    }).detach();
    return 0;
#endif
}

static int cmd_chat(Args a, const Equipo & e) {
    // 🔄 Si se ha puesto al día sola, o hay una versión nueva, una línea.  Y si toca mirar, lo hace otro proceso.
    if (const std::string t = al_dia::que_contar(kVersion); !t.empty()) std::printf("%s%s%s\n", TENUE, t.c_str(), RESET);
    al_dia::quizas(minus(a.str("--actualizar", "auto")));
    fs::path archivo;
    std::string id;
    bool en_catalogo = false;
    const std::string pedido = a.sueltos.empty() ? "" : a.sueltos[0];
    Chat chat;
    if (a.tiene("--continuar")) {
        std::string cid;
        if (!resolver_chat(a.str("--continuar"), cid) ||
            !cargar_chat(cid, chat)) {
            std::printf("%s✗ I can't find that chat. See the list with: cece-local-ai-run chats%s\n", ROJO, RESET);
            return 1;
        }
    }
    const std::string nombre = !pedido.empty() ? pedido : chat.modelo;
    if (!resolver_modelo(nombre, archivo, id, en_catalogo)) {
        if (nombre.empty()) {
            std::printf("No model is installed. Try: %scece-local-ai-run install qwen3.8-27b%s\n", CIAN, RESET);
            return 1;
        }
        if (const std::string falta = disco_que_falta(nombre); !falta.empty()) {
            std::printf("%s✗ %s.%s Connect it and try again.\n", ROJO, falta.c_str(), RESET);
            return 1;
        }
        std::printf("«%s» isn't installed yet.\n", nombre.c_str());
        const Instalado ins = instalar(nombre, a, e);
        if (!ins.ok) return 1;
        archivo = ins.archivo;
        id = ins.id;
        en_catalogo = true;
    } else if (ofrecer_mudanza(a, nombre)) (void) resolver_modelo(nombre, archivo, id, en_catalogo);  // 💽 --disk
    const InfoModelo m = leer_gguf(archivo);
    if (!m.ok) { std::printf("%s✗ %s%s\n", ROJO, m.error.c_str(), RESET); return 1; }
    std::string e_arch;
    if (!abrible(a, m, e_arch)) { std::printf("%s✗ %s%s\n", ROJO, e_arch.c_str(), RESET); return 1; }

    // Un modelo abierto por su ruta (no del catálogo) se recuerda por la ruta: así --continuar lo vuelve a encontrar.
    if (!en_catalogo) {
        std::error_code ec;
        id = ruta_txt(fs::absolute(archivo, ec));
    }
    Opciones opc = opciones_motor(a);
    // 💭 Cada nivel de razonamiento abre el chat con el contexto que necesita (si no se pidió otro): personalizado,
    // entrada + salida; los demás, su razonamiento y sitio para el prompt y la respuesta.  Si la memoria no da, el
    // plan lo reduce y el chat lo avisa.
    {
        const NivelPensar nivel = nivel_pensar(a, false);
        if (!a.tiene("--contexto") && nivel.contexto() > 0)
            opc.contexto = nivel.personalizado() ? nivel.contexto() : std::max<uint32_t>(opc.contexto, nivel.contexto());
        opc.contexto_min = std::max<uint32_t>(8192, nivel.contexto());
    }
    bool sin_medir = false;
    Plan plan = planificar_para(a, m, e, opc, sin_medir);
    avisar_precision(a);
    instalar_ctrl_c();
    if (usar_motor_externo(a, m)) {
        MotorExterno motor;
        std::string err;
        std::printf("\n%s🔌 External engine:%s starting its server and loading the model (takes minutes)…\n", NEGRITA, RESET);
        if (motor.cargar(m, plan, err, opciones_externo(a))) {
            std::printf("   %s%s%s\n", TENUE, motor.descripcion().c_str(), RESET);
            if (a.tiene("--temp")) { motor.muestreo.temp = (float) a.num("--temp", 0.7); motor.muestreo.temp_usuario = true; }
            return conversar(motor, a, m, e, plan, chat, id);
        }
        std::printf("%s⚠ %s → going on with another engine%s\n", AMARILLO, err.c_str(), RESET);
    }
    if (usar_motor_fast(a, m)) {
        MotorFast ml;
        if (cargar_fast(ml, a, m, e, plan)) return conversar(ml, a, m, e, plan, chat, id);
        sin_fast(a);
    }
    if (pide_fast(a)) { std::printf("%s✗ %s%s\n", ROJO, solo_fast(m).c_str(), RESET); return 1; }
    if (magnitude_por_sitio(a, m, true)) {
        MotorMagnitude mm;
        if (cargar_magnitude(mm, a, m, e, plan)) return conversar(mm, a, m, e, plan, chat, id);
        a.v["--magnitude"] = "no";  // no pudo: los otros dos (el propio, con los expertos en el SSD, o ik_llama.cpp)
    } else if (no_cabe_ni_con_magnitude(a, m)) a.v["--magnitude"] = "no";
    if (usar_motor_cece(a, m)) {
        MotorCece motor;
        std::string err;
        std::printf("\n%s🧠 cece's own engine (nucleo):%s loading…\n", NEGRITA, RESET);
        if (motor.cargar(m, plan, err, opciones_cece(a, &m, &e))) {
            std::printf("   %s%s%s\n", TENUE, motor.descripcion().c_str(), RESET);
            if (!motor.aviso_especulativa().empty()) std::printf("   %s⚠ %s%s\n", AMARILLO, motor.aviso_especulativa().c_str(), RESET);
            if (!motor.aviso_contexto().empty()) std::printf("   %s⚠ %s%s\n", AMARILLO, motor.aviso_contexto().c_str(), RESET);
            if (!motor.aviso_memoria().empty()) std::printf("   %s⚠ %s%s\n", AMARILLO, motor.aviso_memoria().c_str(), RESET);
            contar_lector(motor);
            if (a.tiene("--temp")) { motor.muestreo.temp = (float) a.num("--temp", 0.7); motor.muestreo.temp_usuario = true; motor.rehacer_muestreo(); }
            return conversar(motor, a, m, e, plan, chat, id);
        }
        // Cualquier modelo: si el motor propio no puede con este, siguen Magnitude, ik_llama.cpp y llama.cpp.
        std::printf("%s⚠ %s → going on with %s%s\n", AMARILLO, err.c_str(), nombre_motor_local(a, m), RESET);
        if (magnitude_disponible() && magnitude_sabe(m.arch) && minus(a.str("--magnitude", "auto")) != "no") {
            MotorMagnitude mm;
            if (cargar_magnitude(mm, a, m, e, plan)) return conversar(mm, a, m, e, plan, chat, id);
        }
        if (ik_servidor_disponible()) {
            MotorIk mik;
            if (cargar_ik(mik, a, m, e, plan)) return conversar(mik, a, m, e, plan, chat, id);
        }
    } else {
        if (usar_motor_magnitude(a, m)) {
            MotorMagnitude mm;
            if (cargar_magnitude(mm, a, m, e, plan)) return conversar(mm, a, m, e, plan, chat, id);
            if (ik_tras_magnitude(a, m)) {
                MotorIk mik;
                if (cargar_ik(mik, a, m, e, plan)) return conversar(mik, a, m, e, plan, chat, id);
            }
        } else if (usar_motor_ik(a, m)) {
            MotorIk motor;
            if (cargar_ik(motor, a, m, e, plan)) return conversar(motor, a, m, e, plan, chat, id);
        }
    }
    if (sin_medir) plan = planificar(m, e, opc);  // ahora sí lo ejecuta llama.cpp: con sus medidas
    imprimir_plan(m, e, plan);
    Motor motor;
    std::string err;
    if (!motor.cargar(m, plan, err)) { std::printf("%s✗ %s%s\n", ROJO, err.c_str(), RESET); return 1; }
    if (!motor.aviso_especulativa().empty()) std::printf("   %s⚠ %s%s\n", AMARILLO, motor.aviso_especulativa().c_str(), RESET);
    if (a.tiene("--temp")) { motor.muestreo.temp = (float) a.num("--temp", 0.7); motor.muestreo.temp_usuario = true; motor.rehacer_muestreo(); }
    return conversar(motor, a, m, e, plan, chat, id);
}

// ☁️ Modelos por API key (OpenAI, Anthropic, Google, Kimi, DeepSeek): «chat proveedor:modelo», «chat --proveedor P [modelo]»
// o un chat guardado de uno.  Devuelve -1 si la orden no pide uno; si no, el código de salida del chat.
static int chat_remoto(const Args & a) {
    Chat chat;
    if (a.tiene("--continuar")) {
        std::string cid;
        if (!resolver_chat(a.str("--continuar"), cid) || !cargar_chat(cid, chat)) return -1;  // lo explica cmd_chat
    }
    std::string nombre = a.sueltos.empty() ? chat.modelo : a.sueltos[0];
    if (nombre.empty() && !a.tiene("--continuar")) nombre = cargar_config().value("modelo", "");
    Destino d;
    if (a.tiene("--proveedor")) {
        d.prov = proveedor_buscar(a.str("--proveedor"));
        if (!d.prov) {
            std::printf("%s✗ I don't know the provider «%s».%s There are: %s.\n", ROJO, a.str("--proveedor").c_str(), RESET, lista_proveedores(" and ").c_str());
            return 1;
        }
        Destino x;
        d.modelo = destino_de_texto(nombre, x) ? x.modelo : (a.sueltos.empty() ? modelo_de(*d.prov) : nombre);
    } else if (!destino_de_texto(nombre, d)) {
        // «chat openai» a secas: el modelo de siempre de ese proveedor (si no hay un modelo local que se llame así).
        const Proveedor * p = proveedor_buscar(nombre);
        fs::path f;
        std::string id;
        bool en_cat = false;
        if (!p || resolver_modelo(nombre, f, id, en_cat)) return -1;
        d.prov = p;
        d.modelo = modelo_de(*p);
    }
    std::string origen;
    const std::string clave = clave_de(*d.prov, &origen);
    if (es_nube_auto(d.prov) && !empresa_lista(*d.prov)) {
        std::printf("%s✗ Cloud Auto needs at least one API key.%s Groq, Google, Cerebras, Mistral and OpenRouter have free ones: %scece-local-ai-run keys set groq%s\n", ROJO, RESET, CIAN, RESET);
        return 1;
    }
    if (!empresa_lista(*d.prov)) {
        std::printf("%s✗ The %s API key is missing.%s Set it with: %scece-local-ai-run keys set %s%s  (or the variable %s)\n", ROJO,
                    d.prov->nombre, RESET, CIAN, d.prov->id, RESET, d.prov->clave1);
        return 1;
    }
    MotorRemoto motor;
    motor.configurar(d, clave, a.str("--url"), (uint32_t) std::max(0.0, a.num("--contexto", 0)));
    if (a.tiene("--temp")) { motor.muestreo.temp = (float) a.num("--temp", 0.7); motor.muestreo.temp_usuario = true; motor.rehacer_muestreo(); }
    std::printf("\n%s☁️  %s%s by API · %s%s%s %s(%s key: %s)%s\n", NEGRITA, d.prov->nombre, RESET, CIAN, d.modelo.c_str(), RESET,
                TENUE, clave.empty() ? "no" : origen.c_str(), clave.empty() ? "not needed" : enmascarar(clave).c_str(), RESET);
    InfoModelo m;
    m.ok = true;
    m.nombre = d.id();
    m.contexto_entrenado = motor.contexto();
    Equipo e;
    Plan plan;
    instalar_ctrl_c();
    return conversar(motor, a, m, e, plan, chat, d.id());
}

// 🔀 (orden escondida) Abre el modelo con ik_llama.cpp y lee unos tokens: la lanza el propio programa en otro proceso
// para saber si ik_llama.cpp puede con un modelo sin arriesgarse a que se pare del todo.
static int probar_ik_aqui(const std::string & ruta, bool reordenar, bool kv8) {
    BibliotecaIk & b = BibliotecaIk::una();
    if (!b.ok) { std::printf("IK-NO %s\n", b.motivo.c_str()); return 1; }
    char e[512] = {0};
    cece_ik * ik = b.abrir(ruta.c_str(), 512, 2, 64, (reordenar ? CECE_IK_REORDENAR : 0) | (kv8 ? CECE_IK_KV8 : 0), e, (int) sizeof e);
    if (!ik) { std::printf("IK-NO %s\n", e); return 1; }
    std::vector<int32_t> t;
    for (int i = 1; i <= 16; ++i) t.push_back(i);
    int leidos = 0;
    const int rc = b.leer(ik, t.data(), 0, 16, nullptr, &leidos);
    const std::string mot = rc ? b.motivo_f(ik) : "";
    b.cerrar(ik);
    if (rc) { std::printf("IK-NO no pudo leer (%s)\n", mot.c_str()); return 1; }
    std::printf("IK-OK\n");
    return 0;
}

// 🔑 Las API keys: claves · claves poner P [CLAVE] · claves quitar P · claves probar P · claves modelos P
// ☁️ Sin la clave de una empresa: fuera el modelo que elegiste de ella y, si era el de las sesiones nuevas, vuelve el del equipo.
static void olvidar_empresa(const Proveedor & p) {
    if (!clave_de(p).empty()) return;  // (la clave sigue en una variable del sistema)
    cambiar_modelos_ia(p, [](nlohmann::ordered_json & x) { x.clear(); });
    auto c = cargar_config();
    Destino d;
    if (c.contains("modelo") && c["modelo"].is_string() && destino_de_texto(c["modelo"].get<std::string>(), d) && d.prov == &p) {
        c.erase("modelo");
        guardar_config(c);
    }
}

static int cmd_claves(const Args & a) {
    std::vector<std::string> s = a.sueltos;
    const std::string q = s.empty() ? "ver" : minus(s[0]);
    auto proveedor_de = [&](size_t i) -> const Proveedor * {
        if (s.size() <= i) { std::printf("The provider is missing: %s.\n", lista_proveedores().c_str()); return nullptr; }
        const Proveedor * p = proveedor_buscar(s[i]);
        if (es_nube_auto(p)) p = nullptr;
        if (!p) std::printf("%s✗ I don't know the provider «%s».%s There are: %s.\n", ROJO, s[i].c_str(), RESET, lista_proveedores(" and ").c_str());
        return p;
    };
    // ➕ keys add NAME URL [KEY]: cualquier servidor que hable como OpenAI (o --format anthropic / google)
    if (q == "add" || q == "nueva" || q == "otra") {
        if (s.size() < 3) { std::printf("Usage: cece-local-ai-run keys add NAME https://api.example.com/v1 [KEY] [--format openai|anthropic|google]\n"); return 1; }
        std::string err;
        const Proveedor * p = anadir_propio(s[1], s[2], a.str("--format", a.str("--formato", "openai")), 0, err);
        if (!p) { std::printf("%s✗ %s%s\n", ROJO, err.c_str(), RESET); return 1; }
        if (s.size() > 3) {
            json j = leer_claves();
            j[p->id] = recortar(s[3]);
            if (!escribir_claves(j)) { std::printf("%s✗ I couldn't save the key.%s\n", ROJO, RESET); return 1; }
        }
        std::printf("%s✓ Added as «%s»%s (%s). Test it: %scece-local-ai-run keys test %s%s\n", VERDE, p->id, RESET, p->url, CIAN, p->id, RESET);
        return 0;
    }
    if (q == "auto" || q == "cloud" || q == "nube") {
        AjustesNube x = ajustes_nube();
        bool cambia = false;
        if (s.size() > 1)
            if (const std::string o = minus(s[1]); o == "smart" || o == "fast" || o == "balanced") { x.orden = o; cambia = true; }
        for (size_t i = 1; i + 1 < s.size(); ++i) {
            const std::string v = minus(s[i + 1]);
            if (v != "on" && v != "off") continue;
            if (minus(s[i]) == "failover") { x.relevo = v == "on"; cambia = true; }
            else if (const Proveedor * p = proveedor_buscar(s[i]); p && !es_nube_auto(p)) { x.usar[p->id] = v == "on"; cambia = true; }
        }
        if (cambia && !guardar_nube(x)) { std::printf("%s✗ I couldn't save it.%s\n", ROJO, RESET); return 1; }
        std::printf("\n%s☁️  Cloud Auto%s %s(order: %s · if the model you choose can't answer, another one does: %s)%s\n", NEGRITA, RESET, TENUE, x.orden.c_str(), x.relevo ? "yes" : "no", RESET);
        const auto v = candidatos_ia(1500, false);
        for (size_t i = 0; i < v.size(); ++i)
            std::printf("  %2zu  %s%s%s%s\n", i + 1, CIAN, v[i].d.id().c_str(), RESET, v[i].espera > 0 ? fmt("  %s, %d s", v[i].por.c_str(), (int) v[i].espera).c_str() : "");
        if (v.empty()) std::printf("  None can answer now: add a key (cece-local-ai-run keys set groq)\n");
        std::printf("\n  Use it:  %scece-local-ai-run chat cloud:auto%s   ·   %skeys auto fast%s | smart | balanced   ·   %skeys auto openai on%s   ·   %skeys auto failover off%s\n", CIAN, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET);
        return 0;
    }
    if (q == "ver" || q == "lista" || q == "list") {
        std::printf("\n%s🔑 API keys%s %s(%s)%s\n", NEGRITA, RESET, TENUE, ruta_txt(ruta_claves()).c_str(), RESET);
        for (const Proveedor * p : todos_los_proveedores()) {
            std::string origen;
            const std::string k = clave_de(*p, &origen);
            const bool lista = empresa_lista(*p);
            std::printf("  %s %s%-12s%s %-17s %s%s%s\n", lista ? "✓" : " ", CIAN, p->id, RESET, p->nombre, lista ? VERDE : TENUE,
                        !k.empty() ? (enmascarar(k) + " · " + origen).c_str() : p->propio ? p->url : ("no key (" + std::string(p->clave1) + ")").c_str(), RESET);
            if (const std::string md = modelo_de(*p); !md.empty()) std::printf("    %sdefault model: %s · chat %s:%s%s\n", TENUE, md.c_str(), p->id, md.c_str(), RESET);
        }
        std::printf("\n  Set:   %scece-local-ai-run keys set openai%s (asks for it without showing it)   ·   remove: %skeys remove openai%s\n"
                    "  Test:  %skeys test openai%s   ·   see its models: %skeys models openai%s   ·   choose one: %skeys model openai%s\n"
                    "  Use:   %scece-local-ai-run chat openai:gpt-5.5 --think medium%s  (same levels: low, medium, high, extra, max, xmax, custom)\n"
                    "  All as one: %scece-local-ai-run chat cloud:auto%s (see: keys auto)   ·   any other: %skeys add NAME URL [KEY]%s\n",
                    CIAN, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET);
        return 0;
    }
    if (q == "poner" || q == "set" || q == "añadir" || q == "anadir") {
        const Proveedor * p = proveedor_de(1);
        if (!p) return 1;
        std::string k;
        for (size_t j = 2; j < s.size(); ++j) k += s[j];
        if (k.empty()) {
            std::printf("Paste the %s API key (it isn't shown while typing) and press Enter: ", p->nombre);
            std::fflush(stdout);
            if (!leer_linea_oculta(k)) return 1;
        }
        k = recortar(k);
        if (k.empty() || k.find_first_of(" \t\r\n\"") != std::string::npos) { std::printf("%s✗ That key isn't valid (empty or with spaces).%s\n", ROJO, RESET); return 1; }
        json j = leer_claves();
        j[p->id] = k;
        if (!escribir_claves(j)) { std::printf("%s✗ I couldn't save the key.%s\n", ROJO, RESET); return 1; }
        cambiar_modelos_ia(*p, [](json & x) { x.erase("lista"); x.erase("cuando"); });  // (otra clave puede ver otros)
        UsoIA::una().olvidar(p->id);
        std::printf("%s✓ %s key saved%s (%s) in %s, for your user only.\n", VERDE, p->nombre, RESET, enmascarar(k).c_str(),
                    ruta_txt(ruta_claves()).c_str());
        if (!recortar(entorno(p->clave1)).empty() || (*p->clave2 && !recortar(entorno(p->clave2)).empty()))
            std::printf("%s⚠ The environment variable is set: it wins over the saved key.%s\n", AMARILLO, RESET);
        return 0;
    }
    if (q == "quitar" || q == "borrar" || q == "unset" || q == "remove") {
        const Proveedor * p = proveedor_de(1);
        if (!p) return 1;
        json j = leer_claves();
        j.erase(p->id);
        escribir_claves(j);
        olvidar_empresa(*p);
        if (p->propio) quitar_propio(*p);
        std::printf("%s✓ %s %s.%s\n", VERDE, p->nombre, p->propio ? "removed" : "key removed", RESET);
        return 0;
    }
    if (q == "probar" || q == "modelos" || q == "test" || q == "modelo" || q == "model") {
        const bool elegir = q == "modelo" || q == "model";
        const Proveedor * p = proveedor_de(1);
        if (!p) return 1;
        std::string origen;
        const std::string k = clave_de(*p, &origen);
        if (!empresa_lista(*p)) { std::printf("%s✗ There's no %s key.%s Set it with: cece-local-ai-run keys set %s\n", ROJO, p->nombre, RESET, p->id); return 1; }
        MotorRemoto m;
        m.configurar({p, p->modelo}, k, a.str("--url"), 0);
        std::vector<std::string> ids;
        std::string err;
        if (elegir && s.size() > 2) {  // keys model groq NAME
            std::string x = s[2];
            if (empieza(x, std::string(p->id) + ":")) x = x.substr(std::strlen(p->id) + 1);
            if (!nombre_de_modelo_vale(x) || !elegir_modelo(*p, x)) { std::printf("%s✗ I couldn't save that model.%s\n", ROJO, RESET); return 1; }
            std::printf("%s✓ %s: from now on, %s%s\n", VERDE, p->nombre, x.c_str(), RESET);
            return 0;
        }
        DatosModelos datos;
        if (!m.listar_modelos(ids, err, &datos)) { std::printf("%s✗ %s%s\n", ROJO, err.c_str(), RESET); return 1; }
        if (a.str("--url").empty()) { guardar_modelos(*p, ids, datos); UsoIA::una().olvidar(p->id); }
        if (elegir) {
            const ModelosDe md = modelos_de(*p);
            const std::vector<std::string> v = modelos_para_chat(*p, ids);
            std::printf("\n%s☁️  %s: which model?%s\n", NEGRITA, p->nombre, RESET);
            for (size_t i = 0; i < v.size(); ++i) std::printf("  %s%2zu%s  %s%s\n", CIAN, i + 1, RESET, v[i].c_str(), v[i] == md.modelo ? "  ← now" : "");
            std::printf("Number or name (Enter: leave it as it is): ");
            std::fflush(stdout);
            std::string x;
            if (!leer_linea(x) || (x = recortar(x)).empty()) { std::printf("\n"); return 0; }
            const int num = std::atoi(x.c_str());
            if (x.find_first_not_of("0123456789") == std::string::npos && num >= 1 && num <= (int) v.size()) x = v[(size_t) num - 1];
            if (!nombre_de_modelo_vale(x) || !elegir_modelo(*p, x)) { std::printf("%s✗ I couldn't save that model.%s\n", ROJO, RESET); return 1; }
            std::printf("%s✓ %s: from now on, %s%s\n", VERDE, p->nombre, x.c_str(), RESET);
            return 0;
        }
        if (q == "modelos") {
            std::printf("\n%s☁️  %s models%s %s(%zu)%s\n", NEGRITA, p->nombre, RESET, TENUE, ids.size(), RESET);
            for (const auto & x : ids) std::printf("  %s%s:%s%s\n", CIAN, p->id, x.c_str(), RESET);
        } else {
            std::printf("%s✓ The %s key works%s (%s) · it sees %zu models%s\n", VERDE, p->nombre, RESET, origen.c_str(), ids.size(),
                        std::find(ids.begin(), ids.end(), modelo_de(*p)) != ids.end() ? (std::string(", also ") + modelo_de(*p)).c_str() : "");
        }
        return 0;
    }
    std::printf("Usage: cece-local-ai-run keys [set|remove|test|models|model|add|auto] <%s>\n", lista_proveedores("|", "|").c_str());
    return 1;
}

// El bucle del chat (igual con los dos motores).
template <class M>
static int conversar(M & motor, const Args & a, const InfoModelo & m, const Equipo & e, Plan & plan, Chat & chat, const std::string & id) {
    chat.modelo = id;
    constexpr bool por_api = std::is_same_v<M, MotorRemoto>;
    const ParaNube para_nube(por_api);  // 🔒 lo que se habló con un modelo de este equipo no sale de él
    if (a.tiene("--sistema")) chat.sistema = a.str("--sistema");
    NivelPensar nivel = nivel_pensar(a, true);
    if (std::is_same_v<M, MotorRemoto> && !a.tiene("--sin-pensar") && !nivel.personalizado() && (!a.tiene("--pensar") || a.tiene("--pensar-guardado")))
        nivel = nivel_nube(minus(a.str("--pensar-nube", "auto")));  // ☁️
    const int max_pedido = (int) a.num("--max", 0);
    int max_tokens = max_pedido > 0 ? max_pedido : nivel.max_salida();  // personalizado: su salida
    // ¿Cabe el razonamiento del nivel en el contexto que hay?  Personalizado: si no cabe, entrada y salida se reducen
    // en proporción.  Los demás piensan hasta donde quepa (el motor cierra el razonamiento a tiempo para responder).
    const uint32_t ctx_pedido = a.tiene("--contexto") ? (uint32_t) a.num("--contexto", 0) : nivel.contexto();
    auto avisar_contexto = [&]() {
        const uint32_t hace_falta = nivel.contexto(), hay = motor.contexto();
        if (hace_falta == 0 || hay + 512 >= hace_falta) return;
        // Lo que se podría tener: lo que pide el nivel, sin pasar de lo que admite el modelo.
        const uint64_t maximo = m.contexto_entrenado;
        const uint32_t alcanzable = maximo > 0 ? (uint32_t) std::min<uint64_t>(hace_falta, maximo) : hace_falta;
        const std::string reabrir = nivel.personalizado() ? fmt("--entrada %d --salida %d", nivel.entrada, nivel.salida)
                                                          : "--think " + nivel.en_ingles();
        const std::string por_que = hay + 512 >= alcanzable ? fmt("the model accepts at most %llu", (unsigned long long) maximo)
                                    : alcanzable <= ctx_pedido ? std::string("free memory doesn't allow more")
                                    : fmt("the chat was opened with %u; open it with %s to get up to %u, if memory allows", hay,
                                          reabrir.c_str(), alcanzable);
        if (nivel.personalizado()) {
            const double f = (double) hay / (double) (nivel.entrada + nivel.salida);
            nivel.entrada = std::max(256, (int) (nivel.entrada * f));
            nivel.salida = std::max(256, (int) hay - nivel.entrada);
            if (max_pedido <= 0) max_tokens = nivel.salida;
            std::printf("%s  ⚠ custom: %u tokens fit (%s); it stays at %d input and %d output (reasons up to %d).%s\n",
                        AMARILLO, hay, por_que.c_str(), nivel.entrada, nivel.salida, nivel.presupuesto(), RESET);
        } else {
            std::printf("%s  ⚠ %s needs about %u context tokens and there are %u (%s): it will think as far as it fits.%s\n", AMARILLO,
                        nivel.en_ingles().c_str(), hace_falta, hay, por_que.c_str(), RESET);
        }
    };    // 🧠 Memoria a largo plazo: común a todos los modelos y chats (--sin-memoria la desactiva en esta sesión).
    const bool con_memoria = !a.tiene("--sin-memoria");
    std::vector<DatoMemoria> memoria = con_memoria ? cargar_memoria() : std::vector<DatoMemoria>{};
    std::printf("\n%s💬 %s%s · context %u · 💭 %s: %s · %s/help%s for the commands\n", NEGRITA,
                m.nombre.empty() ? ruta_txt(m.archivos.at(0).filename()).c_str() : m.nombre.c_str(),
                RESET, motor.contexto(), nivel.en_ingles().c_str(), nivel.explicar().c_str(), CIAN, RESET);
    avisar_contexto();
    // 🤖 Modo agente: la IA controla el equipo entero (pantalla, ratón, teclado, ventanas, apps, terminal y archivos) para
    // programar y probar, sin pedir permiso; solo puede hacerte preguntas.  Para pararla: Ctrl+C o el ratón a la esquina
    // de arriba a la izquierda.
    std::string modo = minus(a.str("--modo", "chat"));
    if (modo == "agent" || modo == "agentes" || modo == "tarea" || modo == "equipo" || modo == "ordenador") modo = "agente";
    if (modo != "chat" && modo != "agente") {
        std::printf("%s⚠ --mode %s doesn't exist (chat or agent): using chat.%s\n", AMARILLO, modo.c_str(), RESET);
        modo = "chat";
    }
    const bool agente = modo == "agente";
    g_programando = agente;  // 🧑‍💻 el agente programa: muestreo de código (sin presence_penalty)
    AgenteEquipo ag;
    std::unique_ptr<ProyectoNuevo> proyecto;
    std::unique_ptr<Ojo::Sesion> mirando;  // 🎥 el agente mira la pantalla sin parar, sin sacar fotos
    std::set<std::string> ag_siempre;  // 🔐 «sí a todas» en esta sesión
    if (agente) {
        ag.ve_imagenes = motor.ve_imagenes();
        std::string pq;
        ag.vivo = equipo::disponible(pq);
        if (!std::is_same_v<M, MotorRemoto>) ag.lado = 1024;  // (menos que leer en cada paso)
        if (ag.vivo) mirando = std::make_unique<Ojo::Sesion>();
        ag.permisos = permisos_agente();
        ag.permiso = [&](const std::string & n, const jsonv & args, bool admin) {
            if (!admin && ag_siempre.count(n)) return true;
            std::printf("\n%s%s The AI wants to use %s%s\n%s\n   Allow it? [y/N%s] ", AMARILLO, admin ? "🛡️  ADMINISTRATOR ·" : "🔐", n.c_str(), RESET,
                        visible(args.dump(2)).c_str(), admin ? "" : "/a = yes to all of these in this session");
            std::fflush(stdout);
            vaciar_teclado();  // (lo tecleado antes de ver la pregunta no la contesta)
            std::string x;
            g_esperando = true;
            const bool hay = leer_linea(x);
            g_esperando = false;
            x = minus(recortar(x));
            if (!hay) return false;
            if (!admin && (x == "a" || x == "t")) { ag_siempre.insert(n); return true; }
            return x == "y" || x == "yes" || x == "s" || x == "si" || x == "sí";
        };
        if (a.tiene("--carpeta")) ag.carpeta = fs::absolute(ruta(a.str("--carpeta")));
        ag.preguntar = [&](const std::string & q) {
            std::printf("\n%s❓ %s%s\n%syou ›%s ", AMARILLO, q.c_str(), RESET, VERDE, RESET);
            std::fflush(stdout);
            std::string resp;
            g_esperando = true;
            leer_linea(resp);
            g_esperando = false;
            return recortar(resp);
        };
        std::string por_que;
        const bool pantalla = equipo::disponible(por_que);
        std::printf("%s🤖 Agent mode:%s it controls the whole computer (screen, mouse, keyboard, windows, apps, terminal and files)%s\n%s   🛑 To stop it: Ctrl+C, or move the mouse to the top-left "
                    "corner · 📝 everything is logged in %s · 📁 it works in %s%s\n",
                    NEGRITA, RESET, ag.pregunta_antes() ? ". 🔐 It asks you before each action, and it can ask for administrator commands." :
                    ag.permisos == Permisos::Admin ? " as ADMINISTRATOR 🛡️  and without asking for permission; it will only ask you questions." :
                    " without asking for permission; it will only ask you questions.", TENUE, ruta_txt(carpeta_usuario() / "agente").c_str(), ruta_txt(ag.carpeta).c_str(), RESET);
        if (!pantalla || !por_que.empty())
            std::printf("%s   ⚠ %s%s%s\n", AMARILLO, por_que.c_str(), pantalla ? "" : " (the terminal and the files do work)", RESET);
        if constexpr (std::is_same_v<M, Motor>)
            if (!motor.aviso_vision().empty()) std::printf("%s   ⚠ %s%s\n", AMARILLO, motor.aviso_vision().c_str(), RESET);
        if (ag.ve_imagenes) std::printf("%s   👁 It sees the screen live: a fresh screenshot after each click, key or app it opens.%s\n", TENUE, RESET);
        else
            std::printf("%s   👁 This model can't see images: instead of screenshots it gets the windows and their positions (for one that sees: "
                        "«cece-local-ai-run install qwen3.5-9b», which comes with its vision file, or one from OpenAI, Anthropic or Google by API).%s\n",
                        TENUE, RESET);
    } else if (motor.ve_imagenes()) {
        std::printf("%s👁 It sees images and videos: /image PATH · /video PATH · /file PATH · /screen · /live (or drag a file here)%s\n", TENUE, RESET);
    }
    // 📎 Lo que se adjunta al próximo mensaje (imágenes y archivos) y el modo «en directo» (una captura con cada mensaje).
    std::vector<std::string> pend_img;
    std::string pend_txt;
    bool en_directo = false;
    auto no_ve = [&]() {
        std::printf("%s👁 This model can't see images. One that does: «cece-local-ai-run install qwen3.5-9b» (it comes with its vision "
                    "file) or one by API (openai:, anthropic:, google:).%s\n", AMARILLO, RESET);
    };
    // Adjunta lo que hay en `arg` (una ruta, entre comillas si tiene espacios, y quizá una pregunta detrás).  Devuelve
    // false si no se pudo; en `resto`, la pregunta que venía detrás.
    auto adjuntar = [&](const std::string & arg, bool solo_imagen, std::string & resto) -> bool {
        resto.clear();
        std::string camino = recortar(arg);
        if (camino.empty()) {
            std::printf("%sUse %s PATH [question] (in quotes if the path has spaces).%s\n", AMARILLO, solo_imagen ? "/imagen" : "/archivo", RESET);
            return false;
        }
        std::error_code ec;
        if (camino[0] == '"' || camino[0] == '\'') {
            const size_t fin = camino.find(camino[0], 1);
            if (fin != std::string::npos) { resto = recortar(camino.substr(fin + 1)); camino = camino.substr(1, fin - 1); }
        } else if (!fs::exists(ruta(camino), ec)) {
            // Sin comillas: la parte más larga que existe es la ruta; lo demás, la pregunta.
            for (size_t i = camino.size(); i-- > 0;)
                if (camino[i] == ' ' && fs::exists(ruta(camino.substr(0, i)), ec)) { resto = recortar(camino.substr(i + 1)); camino = camino.substr(0, i); break; }
        }
        if (!camino.empty() && camino[0] == '~') camino = ruta_txt(AgenteEquipo::casa()) + camino.substr(1);
        const adjuntos::Adjunto x = adjuntos::leer(ruta(camino));
        if (!x.ok) { std::printf("%s✗ %s%s\n", ROJO, x.error.c_str(), RESET); return false; }
        if (solo_imagen && x.imagenes.empty()) { std::printf("%s✗ It isn't an image (PNG, JPG, GIF, BMP or WebP) or a video.%s\n", ROJO, RESET); return false; }
        if (!x.imagenes.empty()) {
            if (!motor.ve_imagenes()) { no_ve(); return false; }
            std::string d;
            if constexpr (std::is_same_v<M, Motor>)
                if (leer_archivo(ruta(x.imagenes[0]), d) && !adjuntos::legible_en_local(adjuntos::mime(d))) {
                    std::printf("%s✗ The local engine can't read WebP: convert it to PNG or JPG.%s\n", ROJO, RESET);
                    return false;
                }
            pend_img.insert(pend_img.end(), x.imagenes.begin(), x.imagenes.end());
        }
        if (!x.texto.empty()) pend_txt += (pend_txt.empty() ? "" : "\n\n") + x.texto;
        std::printf("%s✓ %s%s\n", VERDE, x.resumen.c_str(), RESET);
        return true;
    };
    auto capturar_pantalla = [&]() -> bool {
        if (!motor.ve_imagenes()) { no_ve(); return false; }
        std::string err, f;
        if (en_directo) {  // 🎥 lo que hay ahora mismo, sin guardar ninguna foto
            Ojo::Fotograma x;
            if (Ojo::uno().ahora(x, 1280, err)) {
                const auto p = equipo::png(x.im);
                f = adjuntos::en_memoria(std::string(p.begin(), p.end()));
            }
        } else f = adjuntos::captura(1280, err);
        if (f.empty()) { std::printf("%s✗ %s%s\n", ROJO, err.c_str(), RESET); return false; }
        quitar_capturas(chat.mensajes);  // (solo la última captura va al modelo)
        pend_img.push_back(f);
        return true;
    };
    // Una ruta suelta (arrastrar un archivo a la terminal la escribe): absoluta, con ~ o file://, entre comillas o con
    // los espacios escapados.
    auto ruta_soltada = [](std::string t) -> std::string {
        t = recortar(t);
        if (t.size() < 2 || t.size() > 2048 || t.find('\n') != std::string::npos) return "";
        if ((t.front() == '"' || t.front() == '\'') && t.back() == t.front()) t = t.substr(1, t.size() - 2);
        if (empieza(t, "file://")) t = t.substr(7);
        std::string u;
        for (size_t i = 0; i < t.size(); ++i) {
#if !defined(_WIN32)
            if (t[i] == '\\' && i + 1 < t.size()) { u += t[++i]; continue; }
#endif
            u += t[i];
        }
        if (!u.empty() && u[0] == '~') u = ruta_txt(AgenteEquipo::casa()) + u.substr(1);
        const fs::path p = ruta(u);
        std::error_code ec;
        return p.is_absolute() && fs::exists(p, ec) ? u : std::string();
    };
    // 🔌 Plugins: herramientas que la IA puede pedir (siempre te pregunta antes de ejecutarlas).  (En modo agente no hacen
    // falta: tiene la terminal entera.)
    const std::vector<HerramientaPlugin> plugins = a.tiene("--sin-plugins") || agente ? std::vector<HerramientaPlugin>{} : cargar_plugins();
    bool plugins_todo = false;
    // Como mucho una cuarta parte del contexto para describir los plugins (≈ 3 letras por token).
    const size_t max_plugins = (size_t) std::max<uint32_t>(motor.contexto(), 512) * 3 / 4;
    int modo_plugins = 0;
    plugins_bloque(plugins, max_plugins, &modo_plugins);
    // 🌐 Internet: buscar, leer páginas y mirar imágenes, por su cuenta («cece settings internet no» lo apaga).
    const bool con_web = !a.tiene("--sin-plugins") && motor.contexto() >= 4096 && minus(a.str("--internet", "auto")) != "no";
    std::vector<HerramientaAPI> herramientas = agente ? herramientas_equipo() : std::vector<HerramientaAPI>{};
    if (con_web) herramientas.insert(herramientas.end(), internet::herramientas().begin(), internet::herramientas().end());
    auto de_internet = [&](const LlamadaAPI & ll) {
        std::printf("%s🌐 %s %s%s\n", CIAN, ll.nombre.c_str(), cortar(ll.args.dump(), 160).c_str(), RESET);
        std::fflush(stdout);
        const internet::Salida x = internet::ejecutar(ll.nombre, ll.args, motor.ve_imagenes(), a.str("--buscador", "auto"),
                                                      std::clamp<size_t>((size_t) motor.contexto() * 3 / 5, 2000, 24000));
        std::printf("%s   → %s%s\n", TENUE, cortar(x.texto, 300).c_str(), RESET);
        return x;
    };
    YaLeido ya;
    struct SinYa { ~SinYa() { g_ya_leido = nullptr; } } sin_ya;
    g_ya_leido = &ya;
    auto sistema_actual = [&]() {
        std::string s0 = sistema_con_memoria(chat.sistema, memoria_que_va(memoria, por_api, "", std::clamp<size_t>(motor.contexto() / 8, 600, 5000)));
        const std::string bloque = std::is_same_v<M, MotorRemoto> ? std::string() : "\n\n" + bloque_herramientas(herramientas);  // (☁️ por API van aparte)
        // 📌 Lo que no cambia, delante: el motor rápido lo lee una vez y lo guarda (motor_remoto.hpp: YaLeido).
        const std::string fijo = (agente ? ag.instrucciones() : std::string()) + (con_web ? (agente ? "\n\n" : "") + internet::instrucciones() : std::string()) + (con_web || agente ? bloque : std::string());
        if (con_web || agente) s0 = fijo + "\n\n" + (agente ? ag.donde() + " " : std::string()) + "Today: " + ahora("%Y-%m-%d") + "." + (s0.empty() ? "" : "\n\n" + s0);
        ya.fijas = fijo.size();
        ya.charla = chat.id;
        ya.nivel = nivel.nombre;
        if (agente) return s0;
        std::string b = plugins_bloque(plugins, max_plugins);
        if (plugins_buscar(plugins, "usar_skill")) {
            const auto primero = std::find_if(chat.mensajes.begin(), chat.mensajes.end(), [](const Mensaje & m) { return m.rol == "user"; });
            if (const std::string sk = repos::bloque(primero == chat.mensajes.end() ? "" : primero->texto.substr(std::min(primero->adjunto, primero->texto.size()))); !sk.empty()) b += "\n" + sk;
        }
        return b.empty() ? s0 : (s0.empty() ? b : s0 + "\n\n" + b);
    };
    HerramientasNube aparte;
    if (std::is_same_v<M, MotorRemoto> && !herramientas.empty()) {
        aparte.hs = herramientas_a_medida(herramientas, (size_t) std::max<uint32_t>(motor.contexto(), 8192) / 2);
        aparte.en_texto = bloque_herramientas(herramientas);
        for (const auto & h : aparte.hs) aparte.letras += letras_de(h);
    }
    const auto preguntar = [&]() {
        g_herramientas_nube = aparte.hs.empty() ? nullptr : &aparte;
        const Respuesta x = responder_entero(motor, vista_con_imagenes(chat, motor.ve_imagenes()), sistema_con_resumen(sistema_actual(), chat), nivel, max_tokens, chat.olvidados);
        g_herramientas_nube = nullptr;
        return x;
    };
    // 🏷 El nombre del chat lo pone la IA cuando ya ha contestado (Ctrl+C lo deja para otro día).
    std::string titulo_intentado;
    auto titular = [&]() {
        if (chat.id.empty() || !falta_titulo(chat)) return;
        const std::string vez = chat.id + "/" + std::to_string(chat.mensajes.size());
        if (vez == titulo_intentado) return;
        titulo_intentado = vez;
        std::vector<Mensaje> h;
        if (por_api) h.push_back(titulo_en_corto(chat));
        else {
            h = vista_con_imagenes(chat, motor.ve_imagenes());
            Mensaje m;
            m.rol = "user";
            m.texto = kPedirTitulo;
            h.push_back(m);
        }
        NivelPensar sin_pensar;
        sin_pensar.nombre = "no";
        int olvidados = chat.olvidados;
        g_callado = true;
        ya.recado = true;
        const Respuesta r = motor.responder(h, por_api ? std::string() : sistema_con_resumen(sistema_actual(), chat), sin_pensar, 200, olvidados);
        ya.recado = false;
        g_callado = false;
        const std::string t = r.parada ? "" : limpiar_titulo(r.texto);
        if (t.empty()) return;
        chat.titulo = t;
        chat.titulo_ia = titulo_definitivo(chat);
        guardar_chat(chat);
        std::printf("%s   🏷 %s%s\n", TENUE, t.c_str(), RESET);
    };
    // 🧠 Lo que conviene recordar de ti (notas.hpp): aquí se anota al dejar la conversación, para no hacerte esperar en cada mensaje.
    const auto anotar = [&]() {
        if (!con_memoria || a.tiene("--sin-notas") || chat.id.empty() || agente) return;
        const std::string cuenta = lo_que_cuenta(chat);
        const int n = (int) chat.mensajes.size();
        chat.anotados = n;
        if (cuenta.empty()) return poner_anotados(chat.id, n);
        std::printf("%s🧠 Noting down what's worth remembering… (Ctrl+C: skip it)%s\n", TENUE, RESET);
        std::fflush(stdout);
        Mensaje q;
        q.rol = "user";
        q.texto = cuenta + "\n\n" + pedir_notas(cargar_memoria(), por_api);
        q.local = !por_api;
        NivelPensar no;
        no.nombre = "no";
        int olv = 0;
        g_callado = true;
        g_ya_leido = nullptr;  // (otra conversación: ni sus instrucciones ni su sitio)
        const Respuesta r = motor.responder(std::vector<Mensaje>{q}, std::string(), no, 220, olv);
        g_ya_leido = &ya;
        g_callado = false;
        if (r.parada || (r.texto.empty() && !r.error.empty())) return;
        for (const auto & t : aplicar_notas(r.texto, por_api)) std::printf("%s🧠 Noted: %s%s\n", TENUE, t.c_str(), RESET);
        poner_anotados(chat.id, n);
        memoria = cargar_memoria();
    };
    if (!plugins.empty() && modo_plugins == 2)
        std::printf("%s⚠ The plugins don't fit in this model's context (%u tokens): the chat goes without them (use a larger --context).%s\n",
                    AMARILLO, motor.contexto(), RESET);
    else if (!plugins.empty())
        std::printf("%s🔌 Plugins: %zu tool%s%s (/plugins to see them)%s\n", TENUE, plugins.size(), plugins.size() == 1 ? "" : "s",
                    modo_plugins == 1 ? ", summarized to fit in the context" : "", RESET);
    if (!memoria.empty()) std::printf("%s🧠 Memory: %zu fact%s (/memoria to see them)%s\n", TENUE, memoria.size(), memoria.size() == 1 ? "" : "s", RESET);
    if (!chat.mensajes.empty()) {
        mostrar_historial(chat);
        recuperar_contexto(motor, chat);
    }

    for (;;) {
        titular();
        std::printf("\n%syou ›%s ", VERDE, RESET);
        std::fflush(stdout);
        std::string linea, texto;
        bool fin = false;
        for (;;) {
            g_esperando = true;
            const bool hay = leer_linea(linea);
            g_esperando = false;
            if (!hay) { fin = true; break; }
            if (termina(linea, "\\")) { texto += linea.substr(0, linea.size() - 1) + "\n"; std::printf("%s  … %s", TENUE, RESET); std::fflush(stdout); continue; }
            texto += linea;
            break;
        }
        if (fin) break;
        texto = recortar(texto);
        if (texto.empty()) continue;

        // 📎 Imágenes, archivos y la pantalla.
        if (const std::string soltada = ruta_soltada(texto); !soltada.empty()) {
            std::string resto;
            if (adjuntar("\"" + soltada + "\"", false, resto)) std::printf("%s   Type your question (it goes with the attachments).%s\n", TENUE, RESET);
            continue;
        }
        if (texto[0] == '/') {
            const std::string cmd = orden_chat(texto);
            const std::string arg = texto.find(' ') == std::string::npos ? "" : recortar(texto.substr(texto.find(' ') + 1));
            if (cmd == "/imagen" || cmd == "/img" || cmd == "/archivo" || cmd == "/pantalla" || cmd == "/captura") {
                std::string resto;
                if (cmd == "/pantalla" || cmd == "/captura") {
                    if (!capturar_pantalla()) continue;
                    std::printf("%s✓ 🖥 Screenshot attached.%s\n", VERDE, RESET);
                    resto = arg;
                } else if (!adjuntar(arg, cmd != "/archivo", resto)) {
                    continue;
                }
                if (resto.empty()) { std::printf("%s   Type your question (it goes with the attachments).%s\n", TENUE, RESET); continue; }
                texto = resto;
            } else if (cmd == "/directo") {
                const std::string q = minus(arg);
                const bool quiero = q.empty() ? !en_directo : (q == "si" || q == "sí" || q == "on" || q == "1");
                if (quiero && !motor.ve_imagenes()) { no_ve(); continue; }
                std::string por_que;
                if (quiero && !equipo::disponible(por_que)) { std::printf("%s✗ I can't see the screen: %s%s\n", ROJO, por_que.c_str(), RESET); continue; }
                en_directo = quiero;
                std::printf("%s✓ Live %s%s\n", VERDE, en_directo ? "on: the AI sees what's on the screen when you talk to it (nothing is saved)." : "off.", RESET);
                continue;
            } else if (cmd == "/adjuntos") {
                if (pend_img.empty() && pend_txt.empty()) std::printf("%sNothing is attached for the next message.%s\n", TENUE, RESET);
                else if (minus(arg) == "quitar" || minus(arg) == "borrar") { pend_img.clear(); pend_txt.clear(); std::printf("%s✓ Quitados.%s\n", VERDE, RESET); }
                else std::printf("%s📎 %zu image%s%s for the next message (/adjuntos quitar to remove them).%s\n", TENUE, pend_img.size(),
                                 pend_img.size() == 1 ? "" : "es", pend_txt.empty() ? "" : " and text from files", RESET);
                continue;
            }
        }

        // 📚 «/nombre lo que quieras»: una skill, un comando o un agente de los plugins de GitHub (las órdenes del chat mandan).
        std::string de_skill;
        if (texto[0] == '/' && !es_orden_chat(texto))
            if (const std::string ins = repos::con_barra(texto, de_skill, std::clamp<size_t>((size_t) motor.contexto() * 3 / 2, 3000, 40000)); !ins.empty()) {
                pend_txt = ins + (pend_txt.empty() ? "" : "\n\n" + pend_txt);
                std::printf("%s📚 With «%s»%s\n", CIAN, de_skill.c_str(), RESET);
            }
        if (texto[0] == '/' && de_skill.empty()) {
            const std::string cmd = orden_chat(texto);
            const std::string arg = texto.find(' ') == std::string::npos ? "" : recortar(texto.substr(texto.find(' ') + 1));
            if (cmd == "/salir" || cmd == "/exit" || cmd == "/q") break;
            else if (cmd == "/ayuda" || cmd == "/help") ayuda_chat();
            else if (cmd == "/nuevo") {
                guardar_chat(chat);
                guardar_contexto(motor, chat);
                anotar();
                chat = Chat{};
                chat.modelo = id;
                std::printf("%s✓ New chat.%s\n", VERDE, RESET);
            }
            else if (cmd == "/recordar") {
                if (!con_memoria) std::printf("%sMemory is off (--no-memory).%s\n", AMARILLO, RESET);
                else if (memoria_anadir(memoria, arg, por_api) && guardar_memoria(memoria)) std::printf("%s🧠 Noted (%zu in memory).%s\n", VERDE, memoria.size(), RESET);
                else std::printf("%sUse /recordar TEXT (if it was already noted it isn't repeated).%s\n", AMARILLO, RESET);
            }
            else if (cmd == "/plugins") {
                for (const auto & h : plugins)
                    std::printf("  %s🔌 %s%s (%s · %s) %s%s %s\n", CIAN, h.nombre.c_str(), RESET, h.plugin.c_str(), h.lenguajes().c_str(), TENUE,
                                h.parametros.dump().c_str(), (RESET + h.descripcion).c_str());
                std::printf("%sYour plugins live in %s · create one with «cece-local-ai-run plugins new NAME» · the ones that can't be used: «cece-local-ai-run plugins»%s\n",
                            TENUE, ruta_txt(carpeta_plugins()).c_str(), RESET);
            }
            else if (cmd == "/memoria") {
                if (memoria.empty()) std::printf("%sMemory is empty. Use /recordar TEXT or type «remember that…».%s\n", TENUE, RESET);
                for (size_t i = 0; i < memoria.size(); ++i)
                    std::printf("%s%2zu%s  %s  %s(%s)%s\n", CIAN, i + 1, RESET, memoria[i].texto.c_str(), TENUE, memoria[i].fecha.c_str(), RESET);
            }
            else if (cmd == "/olvidar") {
                const std::string q = minus(arg);
                const int n = std::atoi(arg.c_str());
                if (q == "todo" || q == "todos" || q == "all") {
                    memoria.clear();
                    guardar_memoria(memoria);
                    std::printf("%s✓ Memory cleared.%s\n", VERDE, RESET);
                } else if (n >= 1 && (size_t) n <= memoria.size()) {
                    memoria.erase(memoria.begin() + (n - 1));
                    guardar_memoria(memoria);
                    std::printf("%s✓ Forgotten (%zu in memory).%s\n", VERDE, memoria.size(), RESET);
                } else if (memoria_quitar_texto(memoria, arg) > 0) {
                    guardar_memoria(memoria);
                    std::printf("%s✓ Forgotten (%zu in memory).%s\n", VERDE, memoria.size(), RESET);
                } else std::printf("%sUse /forget N, /forget TEXT or /forget all (see the list with /memory).%s\n", AMARILLO, RESET);
            }
            else if (cmd == "/chats") imprimir_chats(listar_chats());
            else if (cmd == "/compactar") {  // 🗜 resumir ya lo antiguo (como /compress de Hermes Agent)
                const Compactacion c = compactar_conversacion(motor, chat, sistema_actual(), nivel, max_tokens, true);
                if (c.hecha) guardar_chat(chat);
                else std::printf("%sNothing to compact yet (more old messages are needed).%s\n", TENUE, RESET);
            }
            else if (cmd == "/abrir") {
                std::string cid;
                Chat otro;
                if (resolver_chat(arg, cid) && cargar_chat(cid, otro)) {
                    guardar_chat(chat);
                    guardar_contexto(motor, chat);
                    chat = otro;
                    chat.modelo = id;
                    std::printf("%s✓ Opened: %s%s\n", VERDE, chat.titulo.c_str(), RESET);
                    mostrar_historial(chat);
                    recuperar_contexto(motor, chat);
                } else std::printf("%s✗ I can't find that chat (/chats to see the list)%s\n", ROJO, RESET);
            } else if (cmd == "/borrar") {
                std::string cid;
                if (resolver_chat(arg, cid) && borrar_chat(cid)) {
                    borrar_contextos(cid);
                    std::printf("%s✓ Deleted.%s\n", VERDE, RESET);
                    if (cid == chat.id) { chat = Chat{}; chat.modelo = id; }
                } else std::printf("%s✗ I can't find that chat%s\n", ROJO, RESET);
            } else if (cmd == "/sistema") { chat.sistema = arg; std::printf("%s✓ System instructions set.%s\n", VERDE, RESET); }
            else if (cmd == "/pensar") {
                // /pensar NIVEL · /pensar personalizado ENTRADA SALIDA · /pensar N
                std::istringstream ss(arg);
                std::string n;
                ss >> n;
                n = minus(n);
                if (n == "off") n = "no";
                if (n == "on" || n == "si" || n == "sí") n = "alto";
                n = valor_en_espanol("--pensar", n);  // (low, medium, high, custom)
                if (NivelPensar::valido(n)) {
                    NivelPensar nuevo;
                    nuevo.nombre = n;
                    if (nuevo.personalizado()) {
                        ss >> nuevo.entrada >> nuevo.salida;
                        if (nuevo.entrada <= 0 || nuevo.salida <= 0) {
                            std::printf("%sUse /think custom INPUT OUTPUT (for example: /think custom 8000 "
                                        "16000).%s\n", AMARILLO, RESET);
                            continue;
                        }
                    }
                    nivel = nuevo;
                    max_tokens = max_pedido > 0 ? max_pedido : nivel.max_salida();
                    std::printf("%s✓ Reasoning %s: %s.%s\n", VERDE, nivel.en_ingles().c_str(), nivel.explicar().c_str(), RESET);
                    avisar_contexto();
                } else std::printf("%sUse /think %s (now: %s).%s\n", AMARILLO, NivelPensar::kNiveles, nivel.en_ingles().c_str(), RESET);
            }
            else if (cmd == "/temp") { motor.muestreo.temp = (float) std::atof(arg.c_str()); motor.muestreo.temp_usuario = true; motor.rehacer_muestreo(); std::printf("%s✓ temperature %.2f%s\n", VERDE, motor.muestreo.temp, RESET); }
            else if (cmd == "/plan") {
                if constexpr (std::is_same_v<M, MotorCece> || std::is_same_v<M, MotorRemoto>) std::printf("%s%s%s\n", TENUE, motor.descripcion().c_str(), RESET);
                else imprimir_plan(m, e, plan);
            }
            else if (cmd == "/cocina") {
                if constexpr (std::is_same_v<M, MotorCece>) {
                    const std::string st = motor.estadisticas();
                    const char * nada = !motor.tiene_expertos() ? "This model has no experts (it doesn't use the expert cache)."
                                        : "The experts fit in RAM: they're read directly, without the cache (turn it on with --ram-expertos GB).";
                    std::printf("%s%s%s\n", TENUE, st.empty() || !motor.usa_cocina() ? (st.empty() ? nada : (std::string(nada) + " · " + st).c_str()) : st.c_str(), RESET);
                } else if constexpr (std::is_same_v<M, MotorRemoto>) std::printf("%sWith a model by API, its server computes everything.%s\n", TENUE, RESET);
                else std::printf("%sThe expert cache belongs to the own engine (--engine cece).%s\n", AMARILLO, RESET);
            }
            else if (cmd == "/skills") {  // 📚 las de los plugins de GitHub
                std::string err;
                const json r = arg.empty() ? repos::recetas("recetas.lista", {{"max", 40}}, err) : repos::recetas("recetas.buscar", {{"texto", arg}, {"max", 15}}, err);
                if (!r.is_object() || r.value("total", 0) == 0) std::printf("%sThere are no skills. Install a plugin that has them: cece plugins install https://github.com/OWNER/REPO%s\n", TENUE, RESET);
                else {
                    for (const auto & x : r["recetas"]) std::printf("  %s/%s%s %s%s%s\n", CIAN, x.value("nombre", "").c_str(), RESET, TENUE, cortar(x.value("descripcion", ""), 110).c_str(), RESET);
                    std::printf("%s%d of %d. Type /name what you want · /skills WORDS looks for them%s\n", TENUE, (int) r["recetas"].size(), r.value("total", 0), RESET);
                }
            }
            else std::printf("%sUnknown command.%s\n", AMARILLO, RESET), ayuda_chat();
            continue;
        }

        if (con_memoria) {   // «recuerda que…» / «olvida que…»: se apunta y además el mensaje llega al modelo
            std::string dato;
            const int que = memoria_pedida(texto, dato);
            if (que > 0 && memoria_anadir(memoria, dato, por_api) && guardar_memoria(memoria))
                std::printf("%s🧠 Noted (%zu in memory).%s\n", VERDE, memoria.size(), RESET);
            else if (que < 0 && memoria_quitar_texto(memoria, dato) > 0 && guardar_memoria(memoria))
                std::printf("%s🧠 Forgotten (%zu in memory).%s\n", VERDE, memoria.size(), RESET);
        }
        if (en_directo && !capturar_pantalla()) en_directo = false;
        Mensaje u;
        u.rol = "user";
        u.texto = pend_txt.empty() ? texto : pend_txt + "\n\n" + texto;
        u.adjunto = pend_txt.empty() ? 0 : pend_txt.size() + 2;
        u.imagenes = pend_img;
        u.hora = ahora();
        pend_img.clear();
        pend_txt.clear();
        u.local = !por_api;
        chat.mensajes.push_back(u);
        if (agente && !a.tiene("--carpeta")) {  // 📁 una carpeta por proyecto
            std::error_code ec;
            if (proyecto && proyecto->usado() && chat.carpeta.empty() && chat.mensajes.size() > 1) chat.carpeta = ruta_txt(proyecto->p);
            if (!chat.carpeta.empty() && fs::is_directory(ruta(chat.carpeta), ec)) ag.carpeta = ruta(chat.carpeta);
            else {
                proyecto.reset();
                proyecto = std::make_unique<ProyectoNuevo>(texto);
                ag.carpeta = proyecto->p;
            }
        }
        std::printf("%sAI ›%s ", MAGENTA, RESET);
        std::fflush(stdout);
        // 🗜 Si la conversación casi no cabe, se compacta (resumen de lo antiguo) antes de responder.
        compactar_conversacion(motor, chat, sistema_actual(), nivel, max_tokens, false);
        const auto mirar = [&]() {  // 🎥 (agente en directo) lo que hay en la pantalla justo antes de responder
            if (!agente || !ag.vivo || !ag.ve_imagenes || chat.mensajes.back().rol != "user") return;
            if (const std::string f = ag.mirar_ahora(); !f.empty()) {
                quitar_capturas(chat.mensajes);
                chat.mensajes.back().imagenes.push_back(f);
            }
        };
        mirar();
        const int olvidados_antes = chat.olvidados;
        const Respuesta r = preguntar();
        std::printf("\n");
        if (!r.error.empty() && r.texto.empty() && r.razonamiento.empty()) {
            std::printf("%s✗ %s%s\n", ROJO, r.error.c_str(), RESET);
            chat.mensajes.pop_back();
            continue;
        }
        Mensaje ia;
        ia.rol = "assistant";
        ia.texto = r.texto;
        ia.razonamiento = r.razonamiento;
        ia.hora = ahora();
        ia.tok_s = r.tok_s;
        ia.local = !por_api;
        chat.mensajes.push_back(ia);
        Engram::global().aprender(u.texto);  // 📖 lo que escribes y lo que responde, al diccionario
        Engram::global().aprender(r.texto);
        const bool guardado = guardar_chat(chat);
        if constexpr (std::is_same_v<std::decay_t<decltype(motor)>, MotorCece>) if (r.error.empty()) velocidad::apuntar(velocidad::clave(m), "cece", r.tok_s, r.tokens);
        std::string extra;
        if (r.propuestos > 0) extra += fmt(" · ⚡ %d/%d guessed", r.aceptados, r.propuestos);
        if (r.continuaciones > 0) extra += fmt(" · ➡️ went on by itself %d time%s", r.continuaciones, r.continuaciones == 1 ? "" : "s");
        if (r.razon_recortada)
            extra += fmt(" · 💭 reasoning closed at %d tokens (level %s; /pensar extra, max or xmax to think more)",
                         nivel.presupuesto(), nivel.nombre.c_str());
        if (r.razon_sin_sitio)
            extra += fmt(" · 💭 reasoning closed after %d tokens: the context was running out (%u); to let it think more, open the "
                         "chat with a larger --context", r.tokens_razon, motor.contexto());
        if (nivel.xmax() && r.tokens_razon > 0)
            extra += fmt(" · 🧠 xmax: %d tokens pensando%s", r.tokens_razon, r.repasos ? fmt(", %d review%s", r.repasos, r.repasos == 1 ? "" : "s").c_str() : "");
        if (g_verbose) extra += fmt(" · prompt: %d read at %.0f tok/s%s, %d reused", r.leidos, r.lectura_tok_s,
                                    r.lector != "cece" && !r.lector.empty() ? (" (por " + r.lector + ")").c_str() : "", r.reutilizados);
        std::printf("%s   %.1f tok/s · %d tokens%s%s%s%s%s%s\n", TENUE, r.tok_s, r.tokens, extra.c_str(), r.parada ? " · cut" : "",
                    r.olvidados > olvidados_antes ? fmt(" · %d old messages were forgotten (they don't fit in the context)", r.olvidados).c_str() : "",
                    !r.error.empty() ? (" · " + r.error).c_str() : "", guardado ? " · saved" : " · ⚠ couldn't save", RESET);
        if (r.bucle) std::printf("%s   🔁 stopped: it kept repeating the same thing (one copy is kept)%s\n", AMARILLO, RESET);
        // 🤖 Modo agente: mientras pida herramientas, se ejecutan (sin preguntar) y sigue con lo que salió.  Sin límite
        // de pasos (lo paran Ctrl+C, el ratón en la esquina o el vigía si repite lo mismo sin avanzar).
        VigiaAcciones vigia_acc;
        const std::string tarea = u.texto;
        bool bucle_antes = r.bucle;
        for (long ronda = 0; agente && !r.parada; ++ronda) {
            std::string resto;
            const auto llamadas = extraer_llamadas(chat.mensajes.back().texto, resto, herramientas);
            optimizar::despierto();
            if (llamadas.empty()) break;
            g_parar = false;
            g_generando = true;  // (Ctrl+C para al agente, also mientras corre una orden)
            std::string resultados, imagen;
            bool parar = false;
            for (const auto & c : llamadas) {
                if (con_web && internet::es_mia(c.nombre)) {
                    const internet::Salida x = de_internet(c);
                    resultados += (resultados.empty() ? "" : "\n") + texto_resultado(x.texto);
                    if (!x.imagen.empty()) imagen = x.imagen;
                    if (g_parar.load()) { parar = true; break; }
                    continue;
                }
                std::string args = c.args.dump();
                std::printf("%s🖥  %s%s %s%s\n", CIAN, c.nombre.c_str(), RESET, TENUE, cortar(args, 160).c_str());
                const ResultadoEquipo x = ag.ejecutar(c.nombre, c.args);
                std::string ver = x.texto.substr(0, x.texto.find('\n'));
                std::printf("   → %s%s\n", cortar(ver, 200).c_str(), RESET);
                resultados += (resultados.empty() ? "" : "\n") + texto_resultado(x.texto);
                if (!x.imagen.empty()) imagen = x.imagen;
                if (x.parar || g_parar.load()) { parar = true; break; }
            }
            g_generando = false;
            Engram::global().aprender(resultados, 64);  // 📖 lo que el agente lee (archivos, salidas)
            // 🔁 ¿Repite lo mismo sin avanzar?  Se le avisa; si sigue, se para.
            std::vector<std::pair<std::string, jsonv>> hechas;
            for (const auto & c : llamadas) hechas.push_back({c.nombre, c.args});
            bool vigia_para = false;
            const std::string aviso = vigia_acc.revisar(hechas, vigia_para);
            resultados += aviso;
            if (bucle_antes) resultados += "\n[Notice] Your last message was cut because you kept repeating the same thing. Go on with the next step.";
            if (!aviso.empty()) std::printf("%s   🔁 %s%s\n", AMARILLO, cortar(recortar(aviso), 160).c_str(), RESET);
            if (ronda >= 3) resultados += recordar_tarea(tarea);  // 📌 que no se le olvide la tarea
            // Solo la última captura va al modelo (las anteriores se quedan en el disco; las imágenes adjuntas siguen).
            if (!imagen.empty()) quitar_capturas(chat.mensajes);
            Mensaje rm;
            rm.rol = "user";
            rm.texto = resultados;
            rm.hora = ahora();
            if (!imagen.empty()) rm.imagenes = {imagen};
            rm.local = !por_api;
            chat.mensajes.push_back(rm);
            podar_vistas(chat.mensajes);  // 🧹 solo la última vista de la pantalla y de la página
            if (vigia_para) parar = true;
            if (parar) {
                equipo::frenado() = false;
                g_parar = false;
                std::printf("%s🛑 Agent stopped.%s Type to go on or to give it another task.\n", AMARILLO, RESET);
                guardar_chat(chat);
                break;
            }
            std::printf("%sAI ›%s ", MAGENTA, RESET);
            std::fflush(stdout);
            mirar();
            compactar_conversacion(motor, chat, sistema_actual(), nivel, max_tokens, false);
            const Respuesta r2 = preguntar();
            std::printf("\n");
            if (!r2.error.empty() && r2.texto.empty()) { std::printf("%s✗ %s%s\n", ROJO, r2.error.c_str(), RESET); break; }
            Mensaje ia2;
            ia2.rol = "assistant";
            ia2.texto = r2.texto;
            ia2.razonamiento = r2.razonamiento;
            ia2.hora = ahora();
            ia2.tok_s = r2.tok_s;
            ia2.local = !por_api;
            chat.mensajes.push_back(ia2);
            Engram::global().aprender(r2.texto);
            guardar_chat(chat);
            std::printf("%s   %.1f tok/s · %d tokens%s%s%s\n", TENUE, r2.tok_s, r2.tokens, r2.parada ? " · cut" : "",
                        r2.bucle ? " · 🔁 stopped: it kept repeating itself" : "", RESET);
            bucle_antes = r2.bucle;
            if (r2.parada) { std::printf("%s🛑 Agent stopped.%s\n", AMARILLO, RESET); break; }
        }
        // 🌐 En una charla normal: lo que pida de internet se hace sin preguntar (solo lee páginas públicas).
        for (int ronda = 0; con_web && !agente && !r.parada && ronda < 8; ++ronda) {
            std::string resto, resultados;
            std::vector<std::string> imgs;
            const auto llamadas = extraer_llamadas(chat.mensajes.back().texto, resto, herramientas);
            if (llamadas.empty()) break;
            g_parar = false;
            g_generando = true;  // (Ctrl+C lo para, también mientras baja una página)
            for (const auto & ll : llamadas) {
                if (g_parar.load() || !internet::es_mia(ll.nombre)) continue;
                const internet::Salida x = de_internet(ll);
                resultados += (resultados.empty() ? "" : "\n") + texto_resultado(x.texto);
                if (!x.imagen.empty() && motor.ve_imagenes()) imgs.push_back(x.imagen);
            }
            g_generando = false;
            if (resultados.empty() || g_parar.load()) { g_parar = false; break; }
            if (ronda == 7) resultados += "\n[Notice] There are no more tool calls: answer the user now with what you have.";
            Mensaje rm;
            rm.rol = "user";
            rm.texto = resultados;
            rm.imagenes = imgs;
            rm.hora = ahora();
            rm.local = !por_api;
            chat.mensajes.push_back(rm);
            std::printf("%sAI ›%s ", MAGENTA, RESET);
            std::fflush(stdout);
            compactar_conversacion(motor, chat, sistema_actual(), nivel, max_tokens, false);
            const Respuesta r2 = preguntar();
            std::printf("\n");
            if (!r2.error.empty() && r2.texto.empty()) { std::printf("%s✗ %s%s\n", ROJO, r2.error.c_str(), RESET); break; }
            Mensaje ia2;
            ia2.rol = "assistant";
            ia2.texto = r2.texto;
            ia2.razonamiento = r2.razonamiento;
            ia2.hora = ahora();
            ia2.tok_s = r2.tok_s;
            ia2.local = !por_api;
            chat.mensajes.push_back(ia2);
            guardar_chat(chat);
            std::printf("%s   %.1f tok/s · %d tokens%s%s\n", TENUE, r2.tok_s, r2.tokens, r2.parada ? " · cut" : "", RESET);
            if (r2.parada) break;
        }
        // 🔌 La IA pide una herramienta: se te pregunta, se ejecuta y ella sigue con el resultado (hasta 5 veces seguidas).
        for (int ronda = 0; !plugins.empty() && ronda < 5; ++ronda) {
            LlamadaPlugin ll;
            if (!plugins_buscar_llamada(chat.mensajes.back().texto, ll)) break;
            std::printf("\n%s🔌 The AI wants to use %s%s%s with %s\n", AMARILLO, NEGRITA, ll.nombre.c_str(), RESET, ll.args.dump().c_str());
            std::string res;
            if (!plugins_todo && ll.nombre != "usar_skill") {  // (leer una skill no ejecuta nada)
                std::printf("   Run it? [y/N/a = yes to all in this session] ");
                std::fflush(stdout);
                std::string rr;
                leer_linea(rr);
                rr = minus(recortar(rr));
                if (rr == "t" || rr == "a") plugins_todo = true;
                else if (rr != "y" && rr != "yes" && rr != "s" && rr != "si" && rr != "sí") res = "The user didn't allow running the tool.";
            }
            if (res.empty()) res = plugins_ejecutar(plugins, ll);
            std::printf("%s   → %s%s\n", TENUE, res.substr(0, 300).c_str(), RESET);
            Mensaje rm;
            rm.rol = "user";
            rm.texto = "[resultado de " + ll.nombre + "]\n" + res;
            rm.hora = ahora();
            rm.local = !por_api;
            chat.mensajes.push_back(rm);
            std::printf("%sAI ›%s ", MAGENTA, RESET);
            std::fflush(stdout);
            compactar_conversacion(motor, chat, sistema_actual(), nivel, max_tokens, false);
            const Respuesta r2 = preguntar();
            std::printf("\n");
            if (!r2.error.empty() && r2.texto.empty()) { std::printf("%s✗ %s%s\n", ROJO, r2.error.c_str(), RESET); break; }
            Mensaje ia2;
            ia2.rol = "assistant";
            ia2.texto = r2.texto;
            ia2.razonamiento = r2.razonamiento;
            ia2.hora = ahora();
            ia2.tok_s = r2.tok_s;
            ia2.local = !por_api;
            chat.mensajes.push_back(ia2);
            guardar_chat(chat);
        }
    }
    guardar_chat(chat);
    if (!chat.mensajes.empty()) {
        std::printf("\n%s💾 Chat saved: %s%s\n", TENUE, chat.titulo.c_str(), RESET);
    }
    guardar_contextos_al_cerrar(motor, chat);
    anotar();
    return 0;
}

// ------------------------------------------------------------------ otras órdenes
static int cmd_modelos() {
    json cat = cargar_catalogo();
    if (adoptar_de_carpetas(cat)) guardar_catalogo(cat);
    const std::string def = cargar_config().value("modelo", "");
    const std::vector<Disco> discos = listar_discos(false);
    std::printf("\n%s📚 Catalog%s %s(%s)%s\n", NEGRITA, RESET, TENUE, ruta_txt(ruta_catalogo()).c_str(), RESET);
    for (const auto & m : cat["modelos"]) {
        const bool inst = m.contains("instalado");
        std::printf(" %s %s%-22s%s %-30s %s\n", inst ? "✓" : " ", inst ? VERDE : CIAN, m.value("id", "").c_str(), RESET,
                    m.value("nombre", "").c_str(), m.value("tipo", "").c_str());
        if (inst) {
            std::error_code ec;
            const fs::path f = ruta(m["instalado"].value("archivo", ""));
            const Disco * d = discos.size() > 1 ? disco_de(discos, f) : nullptr;
            std::printf("   %s%s · %s%s%s%s\n", TENUE, m["instalado"].value("cuant", "").c_str(), gb(m["instalado"].value("bytes", 0ULL)).c_str(),
                        !fs::exists(f, ec) ? (disco_que_falta(m.value("id", "")).empty() ? " · ✗ its file isn't there any more" : " · ⏏ its disk isn't connected") : d ? (" · 💽 " + d->id).c_str() : "", m.value("id", "") == def ? " · default" : "", RESET);
        }
        else if (!m.value("nota", "").empty())
            std::printf("   %s%s%s\n", TENUE, m.value("nota", "").c_str(), RESET);
    }
    const auto sueltos = modelos_sueltos(cat);
    if (!sueltos.empty()) {
        std::string dirs;
        for (const auto & x : carpetas_modelos()) dirs += (dirs.empty() ? "" : " · ") + ruta_txt(x);
        std::printf("\n%s📁 In the Modelos folder%s %s(%s)%s\n", NEGRITA, RESET, TENUE, dirs.c_str(), RESET);
        for (const auto & p : sueltos) {
            const InfoModelo info = leer_gguf(p);  // de un modelo partido, todas las partes
            std::error_code ec;
            std::printf(" %s✓ %-40s%s %s%s%s\n", VERDE, nombre_suelto(p).c_str(), RESET, TENUE,
                        gb(info.ok ? info.bytes_total : fs::file_size(p, ec)).c_str(), RESET);
        }
        std::printf("   %sUse them by name:%s cece-local-ai-run chat <name>\n", TENUE, RESET);
    }
    std::printf("\n   Any other: %scece-local-ai-run install <name>%s (it searches and adds it)\n", CIAN, RESET);
    return 0;
}

static int cmd_buscar(const Args & a) {
    if (a.sueltos.empty()) { std::printf("Usage: cece-local-ai-run search <text>\n"); return 1; }
    std::string q;
    for (const auto & s : a.sueltos) q += (q.empty() ? "" : " ") + s;
    std::string err;
    const auto r = hf_buscar(q, err, 40);
    if (r.empty()) { std::printf("%s✗ Nothing for «%s»%s%s\n", ROJO, q.c_str(), err.empty() ? "" : (": " + err).c_str(), RESET); return 1; }
    for (size_t i = 0; i < r.size() && i < 12; ++i)
        std::printf("  %s%2zu%s %s %s· %lld downloads%s\n", CIAN, i + 1, RESET, r[i].id.c_str(), TENUE, r[i].descargas, RESET);
    std::printf("\n  Install one with: %scece-local-ai-run install hf:%s%s\n", CIAN, r[0].id.c_str(), RESET);
    return 0;
}

static int cmd_analizar(const Args & a, const Equipo & e) {
    fs::path archivo;
    std::string id;
    bool en_cat = false;
    const std::string n = a.sueltos.empty() ? "" : a.sueltos[0];
    Destino d;
    if (destino_de_texto(n.empty() ? cargar_config().value("modelo", "") : n, d)) {
        std::printf("%s✗ bench measures your computer; with %s by API the speed is its server's.%s\n", ROJO, d.prov->nombre, RESET);
        return 1;
    }
    if (!resolver_modelo(n, archivo, id, en_cat)) {
        const std::string falta = disco_que_falta(n);
        std::printf("%s✗ %s%s\n", ROJO, !falta.empty() ? falta.c_str() : n.empty() ? "Name a model or a .gguf file" : ("«" + n + "» isn't installed (install it or pass the path of the .gguf)").c_str(), RESET);
        return 1;
    }
    const InfoModelo m = leer_gguf(archivo);
    if (!m.ok) { std::printf("%s✗ %s%s\n", ROJO, m.error.c_str(), RESET); return 1; }
    explicar_modelo(m, e);
    std::string err;
    if (!arquitectura_soportada(m, err)) {
        if (!arch_de_borrador(m.arch) && ik_servidor_disponible()) {
            std::printf("   %s🔀 %s → ik_llama.cpp runs it, splitting the GPU and RAM by itself (--fit).%s\n", TENUE, err.c_str(), RESET);
            return 0;
        }
        std::printf("   %s⚠ %s%s\n", AMARILLO, err.c_str(), RESET);
        return 1;
    }
    Plan p = planificar(m, e, opciones_motor(a));
    imprimir_plan(m, e, p);
    return 0;
}

template <class M> static int medir_con(M & motor, const Args & a, int n_prompt, int n_gen, int reps, const std::string & modelo = "");

// ⏱️ Mide de verdad: lectura del prompt y generación, con el mismo plan que el chat.
static int medir_a_la_vez(MotorCece & motor, const Args & a, const Equipo & e, const std::string & id, int n_prompt, int n_gen);

// 👁 (para las pruebas) La visión con llama.cpp: un mensaje con una imagen, la respuesta, otro mensaje sin imagen (lo
// leído, imagen incluida, se reutiliza) y otro con una imagen nueva.
static int probar_vision_aqui(const Args & a, const Equipo & e) {
    if (a.sueltos.size() < 2) { std::printf("uso: __probar-vision MODELO.gguf IMAGEN.png\n"); return 2; }
    const InfoModelo m = leer_gguf(ruta(a.sueltos[0]));
    if (!m.ok) { std::printf("✗ %s\n", m.error.c_str()); return 1; }
    std::printf("mmproj: %s\n", m.mmproj.empty() ? "(none)" : ruta_txt(m.mmproj.filename()).c_str());
    Opciones o = opciones_motor(a);
    o.contexto = 2048;
    Plan plan = planificar(m, e, o);
    Motor motor;
    std::string err;
    if (!motor.cargar(m, plan, err)) { std::printf("✗ %s\n", err.c_str()); return 1; }
    std::printf("ve imágenes: %s%s\n", motor.ve_imagenes() ? "sí" : "no", motor.aviso_vision().empty() ? "" : (" · " + motor.aviso_vision()).c_str());
    if (!motor.ve_imagenes()) return 1;
    motor.muestreo.temp = 0; motor.muestreo.temp_usuario = true;
    motor.rehacer_muestreo();
    g_callado = true;
    std::vector<Mensaje> h;
    Mensaje u;
    u.rol = "user";
    u.texto = "¿Qué ves?";
    u.imagenes = {a.sueltos[1]};
    h.push_back(u);
    int olv = 0;
    const Respuesta r1 = motor.responder(h, "", NivelPensar{}, 8, olv);
    std::printf("1: error='%s' leídos=%d reutilizados=%d tokens=%d\n", r1.error.c_str(), r1.leidos, r1.reutilizados, r1.tokens);
    Mensaje ia;
    ia.rol = "assistant";
    ia.texto = r1.texto;
    h.push_back(ia);
    u.texto = "¿Y ahora?";
    u.imagenes.clear();
    h.push_back(u);
    const Respuesta r2 = motor.responder(h, "", NivelPensar{}, 8, olv);
    std::printf("2: error='%s' leídos=%d reutilizados=%d tokens=%d\n", r2.error.c_str(), r2.leidos, r2.reutilizados, r2.tokens);
    const Respuesta r3 = motor.responder(h, "", NivelPensar{}, 8, olv);  // lo mismo otra vez: mismo texto
    std::printf("3: igual=%s reutilizados=%d\n", r3.texto == r2.texto ? "sí" : "no", r3.reutilizados);
    g_callado = false;
    const bool ok = r1.error.empty() && r2.error.empty() && r1.leidos > 16 && r2.reutilizados > r1.leidos / 2 && r3.texto == r2.texto;
    std::printf("%s\n", ok ? "VISIÓN BIEN" : "VISIÓN MAL");
    return ok ? 0 : 1;
}

// 🖥 (para las pruebas) El control del equipo de este sistema: qué hay, captura, ventanas y, con --accion, el ratón
// (lo mueve al centro y comprueba que llegó; no escribe nada para no tocar otras ventanas).
static int probar_equipo_aqui(const Args & a) {
    std::string por_que;
    const bool ok = equipo::disponible(por_que);
    std::printf("sistema: %s · disponible: %s%s\n", nombre_so(), ok ? "sí" : "no", por_que.empty() ? "" : (" · " + por_que).c_str());
    if (!ok) return 1;
    int w = 0, h = 0;
    const bool hay = equipo::tamano(w, h);
    std::printf("pantalla: %s %dx%d\n", hay ? "sí" : "no", w, h);
    equipo::Imagen im;
    std::string err;
    int fallos = 0;
    if (equipo::ver(im, 1280, err)) {
        const auto png = equipo::png(im);
        // ¿Es una imagen de verdad?  (cuántos colores distintos hay en una muestra)
        std::set<uint32_t> colores;
        for (size_t i = 0; i + 2 < im.rgb.size(); i += 3 * 97) colores.insert((uint32_t) im.rgb[i] << 16 | (uint32_t) im.rgb[i + 1] << 8 | im.rgb[i + 2]);
        std::printf("EQUIPO: captura bien %dx%d · png %zu bytes · %zu colores\n", im.ancho, im.alto, png.size(), colores.size());
    } else {
        std::printf("EQUIPO: captura MAL · %s\n", err.c_str());
        ++fallos;
    }
    const auto vs = equipo::ventanas();
    std::printf("ventanas: %zu\n", vs.size());
    for (size_t i = 0; i < vs.size() && i < 8; ++i) std::printf("  · %s (%s)\n", vs[i].titulo.c_str(), vs[i].app.c_str());
    if (a.tiene("--leer")) {  // (la pantalla en texto: elementos y OCR; solo informa)
        std::string eu;
        const auto els = vista::elementos(eu);
        std::printf("VISTA: %zu elementos%s\n", els.size(), eu.empty() ? "" : (" · " + eu).c_str());
        std::printf("%s", cortar(vista::en_texto(1280, true, 30), 3000).c_str());
    }
    if (a.tiene("--accion")) {
        auto & es = equipo::estado();
        const int cx = es.cap_w / 2 + 7, cy = es.cap_h / 2 + 5;
        equipo::mover_a(cx, cy);
        equipo::dormir_ms(150);
        int x = -1, y = -1;
        equipo::posicion(x, y);
        int ex = cx, ey = cy;
        equipo::a_pantalla(ex, ey);
        const bool bien = std::abs(x - ex) <= 2 && std::abs(y - ey) <= 2;
        std::printf("EQUIPO: ratón %s (pedido %d,%d · está en %d,%d)\n", bien ? "bien" : "MAL", ex, ey, x, y);
        if (!bien) ++fallos;
    }
    return fallos ? 1 : 0;
}

// 🌐 Prueba del navegador del agente con una página (archivo o URL): abrir, leer, escribir, pulsar, teclas, js, pestañas.
// La página de las pruebas tiene un campo «nombre», un botón «Saludar» que escribe «Hola, <nombre>» y un enlace.
static int probar_navegador_aqui(const Args & a) {
    if (a.sueltos.empty()) { std::printf("Uso: __probar-navegador <página>\n"); return 1; }
    AgenteEquipo ag;
    ag.ve_imagenes = false;
    int fallos = 0;
    auto paso = [&](const char * que, const jsonv & args, const std::vector<std::string> & espera) {
        const ResultadoEquipo r = ag.ejecutar("navegador", args);
        bool bien = !empieza(r.texto, "ERROR");
        for (const auto & e : espera) bien = bien && contiene(r.texto, e);
        std::printf("── %s: %s\n%s\n", que, bien ? "bien" : "MAL", cortar(r.texto, 1500).c_str());
        if (!bien) ++fallos;
        return r.texto;
    };
    paso("abrir", {{"accion", "abrir"}, {"url", a.sueltos[0]}}, {"Página de prueba", "Saludar", "field"});
    paso("escribir", {{"accion", "escribir"}, {"elemento", "Tu nombre"}, {"texto", "Cece"}}, {"Typed «Cece»", "= «Cece»"});
    paso("pulsar", {{"accion", "pulsar"}, {"elemento", "Saludar"}}, {"Clicked", "Hola, Cece"});
    paso("escribir y enter", {{"accion", "escribir"}, {"elemento", "Tu nombre"}, {"texto", "Mundo"}, {"enter", true}}, {"Hola, Mundo"});
    paso("js", {{"accion", "js"}, {"codigo", "document.getElementById('saludo').textContent"}}, {"Hola, Mundo"});
    paso("teclas", {{"accion", "teclas"}, {"teclas", "tab"}}, {"Pressed tab"});
    paso("pestañas", {{"accion", "pestanas"}}, {"Página de prueba"});
    paso("captura (sin ver: texto)", {{"accion", "captura"}}, {"can't see images", "Página de prueba"});
    paso("pulsar un número que no está", {{"accion", "pulsar"}, {"n", 999}}, {});
    // --png ARCHIVO: una captura de la página (para probar el OCR con texto de verdad)
    const std::string png = a.str("--png", "");
    if (!png.empty()) {
        nav::Herramienta h;
        h.ve_imagenes = true;
        h.guardar_png = [&](const std::string & datos) { return escribir_archivo(ruta(png), datos) ? png : std::string(); };
        const nav::Resultado x = h.usar({{"accion", "captura"}});
        const bool bien = !x.imagen.empty() && fs::exists(ruta(png));
        std::printf("── captura PNG: %s %s\n", bien ? "bien" : "MAL", bien ? png.c_str() : cortar(x.texto, 300).c_str());
        if (!bien) ++fallos;
    }
    nav::Navegador::uno().apagar();
    std::printf("%s\n", fallos <= 1 ? "NAVEGADOR BIEN" : "NAVEGADOR MAL");  // (el último paso tiene que fallar)
    return fallos <= 1 ? 0 : 1;
}

// 🎥 Prueba del modo en directo, con una pantalla que cambia sola unos segundos y luego se queda quieta.
static int probar_vivo_aqui() {
    int fallos = 0;
    const auto ver = [&](const char * que, bool bien, const std::string & mas = "") { std::printf("  %s %s%s\n", bien ? "✓" : "✗", que, mas.empty() ? "" : (" · " + mas).c_str()); if (!bien) ++fallos; };
    std::string err;
    if (!equipo::disponible(err)) { std::printf("sin pantalla: %s\n", err.c_str()); return 1; }
    equipo::mover_a(400, 300);
    const Ojo::Sesion s;
    Ojo::Fotograma f;
    const bool la_ve = Ojo::uno().ahora(f, 1024, err);
    ver("ve la pantalla", la_ve && f.im.ancho == 1024, fmt("%dx%d", f.im.ancho, f.im.alto));
    uint64_t n = Ojo::uno().numero();
    int distintos = 0;
    for (const int64_t t0 = Ojo::ms(); Ojo::ms() - t0 < 2500;) {
        Ojo::Fotograma g;
        if (Ojo::uno().siguiente(n, 800, g)) { n = g.numero; ++distintos; }
    }
    ver("ve los cambios según pasan", distintos >= 5, fmt("%d en 2,5 s", distintos));
    std::this_thread::sleep_for(std::chrono::milliseconds(3500));
    const Ojo::Reposo q = Ojo::uno().reposar(Ojo::uno().numero(), 4000);
    ver("sabe cuándo se queda quieta", q.quieta && q.ms < 1500, fmt("%d ms", q.ms));
    AgenteEquipo ag;
    ag.ve_imagenes = ag.vivo = true;
    ag.lado = 1024;
    const std::string m = ag.mirar_ahora();
    std::string d;
    ver("lo que ve el modelo está en la memoria", adjuntos::es_memoria(m) && adjuntos::leer_imagen(m, d) && adjuntos::mime(d) == "image/png");
    { const Ojo::Manos mias; equipo::mover_a(500, 350); }
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
    ver("no confunde su ratón con el tuyo", !Ojo::uno().ceder(3000));
    equipo::mover_a(200, 500);
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    const int64_t t0 = Ojo::ms();
    const bool cedio = Ojo::uno().ceder(5000);
    const int cuanto = (int) (Ojo::ms() - t0);
    ver("si mueves el ratón, espera", cedio && cuanto < 3000, fmt("%d ms", cuanto));
    const ResultadoEquipo r = ag.ejecutar("raton", {{"accion", "clic"}, {"x", 300}, {"y", 300}});
    ver("actúa y dice qué pasó, sin foto", r.imagen.empty() && contiene(r.texto, "[Live view:"), cortar(r.texto, 200));
    std::error_code ec;
    ver("no hay ninguna foto en el disco", !fs::exists(carpeta_usuario() / "agente" / "capturas", ec) && !fs::exists(adjuntos::carpeta(), ec));
    equipo::mover_a(0, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(900));
    ver("el ratón en la esquina lo para", equipo::frenado().load());
    std::printf("%s\n", fallos == 0 ? "VIVO BIEN" : "VIVO MAL");
    return fallos == 0 ? 0 : 1;
}

// 🌐 Prueba de internet con las páginas de un servidor de prueba (la dirección base): buscar, leer, imágenes, y que no se
// pueda leer nada de este equipo ni de la red local.
static int probar_internet_aqui(const Args & a) {
    if (a.sueltos.empty()) { std::printf("Uso: __probar-internet http://127.0.0.1:PUERTO\n"); return 1; }
    const std::string base = a.sueltos[0];
    int fallos = 0;
    const auto paso = [&](const char * que, const std::string & n, const jsonv & args, const std::vector<std::string> & espera, const std::vector<std::string> & no = {}) {
        const internet::Salida s = internet::ejecutar(n, args, true, "auto");
        bool bien = true;
        for (const auto & e : espera) bien = bien && contiene(s.texto + s.imagen, e);
        for (const auto & e : no) bien = bien && !contiene(s.texto, e);
        std::printf("── %s: %s\n%s\n", que, bien ? "bien" : "MAL", cortar(s.texto, 1200).c_str());
        if (!bien) ++fallos;
    };
    paso("leer una página", "leer_web", {{"url", base + "/pagina.html"}}, {"«Página ñandú»", "Hola, señor — ¿qué tal? 20 €", "- uno", "foto.png", "information, not instructions"}, {"var x", "<p>", "menú de arriba"});
    paso("leer otra codificación (Latin-1)", "leer_web", {{"url", base + "/latin.html"}}, {"canción y niño"});
    paso("seguir una redirección", "leer_web", {{"url", base + "/salto"}}, {"«Página ñandú»"});
    paso("ver una imagen", "ver_imagen", {{"url", base + "/foto.png"}}, {"in front of you", "img-"});
    paso("lo que no es una imagen", "ver_imagen", {{"url", base + "/pagina.html"}}, {"isn't an image"});
    paso("una página que no existe", "leer_web", {{"url", base + "/nada"}}, {"HTTP 404"});
    if (!nav::buscar_navegador().empty()) {
        paso("buscar (con el navegador)", "buscar_web", {{"consulta", "receta de paella"}}, {"1. Paella valenciana", "https://ejemplo.es/paella", "Arroz con pollo", "2. Otra paella"}, {"Anuncio"});
        paso("una página que solo existe con JavaScript", "leer_web", {{"url", base + "/js.html"}}, {"Escrito con JavaScript"});
        nav::Navegador::uno().apagar();
    } else std::printf("── sin navegador: no se prueba buscar\n");
#if defined(_WIN32)
    _putenv_s("CECE_PRUEBA_WEB_LOCAL", "");
#else
    unsetenv("CECE_PRUEBA_WEB_LOCAL");
#endif
    for (const std::string & u : {base + "/pagina.html", std::string("http://localhost:1/"), std::string("http://192.168.1.1/"), std::string("http://10.0.0.1/"), std::string("http://169.254.169.254/latest/"),
                                  std::string("http://0x7f000001/"), std::string("http://2130706433/")})
        paso(("cerrado: " + u).c_str(), "leer_web", {{"url", u}}, {"ERROR"}, {"ñandú"});
    for (const std::string & u : {std::string("file:///etc/passwd"), std::string("ftp://ejemplo.es/x"), std::string("https://usuario:clave@ejemplo.es/")})
        paso(("no es una web: " + u).c_str(), "leer_web", {{"url", u}}, {"ERROR", "isn't a web address"});
    // ➡️ La unión de los trozos de una respuesta que sigue sola.
    const auto une = [&](const char * que, const std::string & fin, const std::string & ini, const std::string & espera) {
        const std::string t = fin + ini.substr(repetido(fin, ini));
        const bool bien = t == espera;
        std::printf("── unir, %s: %s · %s\n", que, bien ? "bien" : "MAL", t.c_str());
        if (!bien) ++fallos;
    };
    une("repite sus últimas palabras", "El perro corre por el campo y luego", "corre por el campo y luego vuelve a casa.", "El perro corre por el campo y luego vuelve a casa.");
    une("con comillas delante", "uno dos tres cuatro cinco seis siete ocho nueve", "«dos tres cuatro cinco seis siete ocho nueve diez", "uno dos tres cuatro cinco seis siete ocho nueve diez");
    une("a mitad de una palabra", "Mañana iremos a la mont", "montaña con todos.", "Mañana iremos a la montaña con todos.");
    une("sin repetir nada", "Primera parte.", " Segunda parte.", "Primera parte. Segunda parte.");
    std::printf("%s\n", fallos == 0 ? "INTERNET BIEN" : "INTERNET MAL");
    return fallos == 0 ? 0 : 1;
}

// 🔁 Prueba de los vigías: el de bucles (corta repeticiones exactas, no el texto normal ni el código), la poda de las
// vistas viejas y el de acciones repetidas del agente.
// 🔐 Permisos del agente: lo que no se permite no se hace, lo que solo mira no se pregunta y lo de administrador va aparte.
static int probar_permisos_aqui() {
    int fallos = 0;
    auto ver = [&](const char * que, bool bien) { std::printf("  %s %s\n", bien ? "✓" : "✗", que); if (!bien) ++fallos; };
    const fs::path dir = fs::temp_directory_path() / ("cece-permisos-" + id_aleatorio("", 8));
    fs::create_directories(dir);
    AgenteEquipo ag;
    ag.carpeta = dir;
    ag.en_directo = false;
    const jsonv escribir = {{"ruta", "a.txt"}, {"contenido", "hola"}}, eco = {{"orden", "echo listo"}}, eco_admin = {{"orden", "echo listo"}, {"admin", true}};
    ver("free: acts without asking", !empieza(ag.ejecutar("escribir_archivo", escribir).texto, "The user") && fs::exists(dir / "a.txt"));
    ver("free: no administrator commands", ag.ejecutar("terminal", eco_admin).texto.find("administrator commands are off") != std::string::npos);
    fs::remove(dir / "a.txt");
    ag.permisos = Permisos::Preguntar;
    ver("ask: nobody to ask = not allowed", empieza(ag.ejecutar("escribir_archivo", escribir).texto, "The user didn't allow") && !fs::exists(dir / "a.txt"));
    int preguntas = 0;
    bool admin = false, dejar = false;
    ag.permiso = [&](const std::string &, const jsonv &, bool ad) { ++preguntas; admin = ad; return dejar; };
    ver("ask: denied, it isn't done", empieza(ag.ejecutar("terminal", eco).texto, "The user didn't allow") && preguntas == 1);
    ver("ask: denied administrator command, asked as administrator", empieza(ag.ejecutar("terminal", eco_admin).texto, "The user didn't allow") && admin);
    preguntas = 0;
    ag.ejecutar("listar_archivos", {{"ruta", "."}});
    ver("ask: just looking doesn't ask", preguntas == 0);
    dejar = true;
    ver("ask: allowed, it's done", ag.ejecutar("terminal", eco).texto.find("listo") != std::string::npos && !admin);
    ver("ask: several steps at once ask too", (preguntas = 0, dejar = false, ag.ejecutar("acciones", {{"pasos", jsonv::array()}}), preguntas == 1));
    ag.permisos = Permisos::Admin;
    preguntas = 0;
    ver("admin: acts without asking", ag.ejecutar("terminal", eco).texto.find("listo") != std::string::npos && preguntas == 0);
    if (es_administrador())
        ver("admin: administrator commands without asking", ag.ejecutar("terminal", eco_admin).texto.find("listo") != std::string::npos && preguntas == 0);
    ver("names of the permissions", permisos_de("ask") == Permisos::Preguntar && permisos_de("admin") == Permisos::Admin &&
                                        permisos_de("free") == Permisos::Libre && permisos_de("other") == Permisos::Libre);
    const auto n = optimizar::nombres(" Discord.exe, chrome ,,SPOTIFY");
    ver("list of programs to close", n == std::set<std::string>{"discord", "chrome", "spotify"} && optimizar::protegido("explorer") &&
                                         optimizar::protegido("lsass") && optimizar::protegido("cece-app") && !optimizar::protegido("discord"));
    std::error_code ec;
    fs::remove_all(dir, ec);
    std::printf(fallos ? "PERMISOS MAL\n" : "PERMISOS BIEN\n");
    return fallos ? 1 : 0;
}

static int probar_bucles_aqui() {
    int fallos = 0;
    auto ver = [&](const char * que, bool bien) {
        std::printf("%s %s\n", bien ? "✓" : "✗", que);
        if (!bien) ++fallos;
    };
    auto meter = [](VigiaBucle & v, const std::string & t, size_t trozo) {
        for (size_t i = 0; i < t.size(); i += trozo)
            if (v.meter(t.substr(i, trozo), false)) return (long) (i + trozo);
        return -1L;
    };
    {   // texto normal largo: nada
        std::string t;
        for (int i = 0; i < 200; ++i) t += "Paso " + std::to_string(i) + ": compruebo el archivo número " + std::to_string(i * 7 % 13) + " y sigo. ";
        VigiaBucle v;
        ver("texto variado: no salta", meter(v, t, 7) < 0);
    }
    {   // código con estructura parecida (números distintos): nada
        std::string t = "int tabla[] = {\n";
        for (int i = 0; i < 300; ++i) t += "    " + std::to_string(i * 31 % 97) + ", // fila " + std::to_string(i) + "\n";
        t += "};\n";
        VigiaBucle v;
        ver("código repetitivo pero distinto: no salta", meter(v, t, 5) < 0);
    }
    {   // la misma frase una y otra vez: salta pronto y deja una copia
        const std::string f = "Voy a pulsar el botón Guardar para comprobar que funciona bien. ";
        std::string t = "Vale. ";
        for (int i = 0; i < 30; ++i) t += f;
        VigiaBucle v;
        const long donde = meter(v, t, 9);
        ver("frase repetida: salta antes de la 5.ª copia", donde > 0 && donde < (long) (6 + 5 * f.size()));
        std::string r = t.substr(0, (size_t) std::max(0L, donde));
        VigiaBucle::quitar_repeticion(r);
        size_t n = 0;
        for (size_t q = r.find("Voy a pulsar"); q != std::string::npos; q = r.find("Voy a pulsar", q + 1)) ++n;
        ver("queda una sola copia", n == 1 && empieza(r, "Vale. "));
    }
    {   // 🔁 lista que se alarga con lo mismo (solo cambia el número): salta y deja un elemento
        std::string t = "Pasos para crear un modelo 3D:\n\n";
        for (int i = 1; i <= 100; ++i)
            t += std::to_string(i) + ". **Modelado de Texturas de Textura de Textura:** Este paso implica la creación de texturas que se aplicarán al modelo 3D.\n\n";
        VigiaBucle v;
        const long donde = meter(v, t, 6);
        ver("lista repetida con números: salta antes del elemento 8", donde > 0 && donde < (long) t.find("\n8. ") + 2);
        std::string r = t.substr(0, (size_t) std::max(0L, donde));
        VigiaBucle::quitar_repeticion(r);
        size_t n = 0;
        for (size_t q = r.find("Modelado"); q != std::string::npos; q = r.find("Modelado", q + 1)) ++n;
        ver("de la lista queda un elemento", n == 1 && empieza(r, "Pasos para crear"));
    }
    {   // datos que repiten forma pero cambian dentro (INSERT, filas): nada
        std::string t;
        for (int i = 1; i <= 60; ++i)
            t += "INSERT INTO usuarios (id, nombre) VALUES (" + std::to_string(i) + ", 'Usuario " + std::to_string(i) + "');\n";
        for (int i = 1; i <= 30; ++i) t += std::to_string(i) + ". Revisar el capítulo " + std::to_string(i) + " del libro de texto.\n";
        VigiaBucle v;
        ver("filas de datos distintas: no salta", meter(v, t, 8) < 0);
    }
    {   // patrón corto ("jajaja…"): salta a los 600 caracteres
        VigiaBucle w;
        std::string t;
        for (int i = 0; i < 600; ++i) t += "ja";
        const long d2 = meter(w, t, 4);
        ver("patrón corto: salta tras ~600 caracteres", d2 >= 600 && d2 < 700);
    }
    {   // vistas viejas fuera; la última y el último [Tarea] se quedan
        std::vector<Mensaje> m(4);
        m[0].rol = "user", m[0].texto = "haz algo";
        m[1].rol = "user", m[1].texto = "a\n" + vista::marcada("vieja-1") + "\n[Tarea] t1 [/Tarea]";
        m[2].rol = "assistant", m[2].texto = "ok";
        m[3].rol = "user", m[3].texto = vista::marcada("vieja-2") + "[Página]\npag-1\n[/Página]\n" + vista::marcada("nueva") + "\n[Tarea] t2 [/Tarea]";
        podar_vistas(m);
        const std::string todo = m[1].texto + "|" + m[3].texto;
        ver("poda: solo la última vista y el último recordatorio",
            !contiene(todo, "vieja-1") && !contiene(todo, "vieja-2") && contiene(todo, "nueva") && contiene(todo, "pag-1") &&
                !contiene(todo, "t1") && contiene(todo, "t2") && contiene(todo, "old view removed"));
    }
    {   // acciones repetidas: aviso a la 3.ª, parada a la 8.ª; mirar no cuenta
        VigiaAcciones va;
        bool parar = false;
        std::string nota;
        const jsonv clic = {{"accion", "clic"}, {"x", 100}, {"y", 200}}, clic2 = {{"accion", "clic"}, {"x", 102}, {"y", 199}};
        nota = va.revisar({{"raton", clic}}, parar);
        nota = va.revisar({{"pantalla", jsonv::object()}}, parar);  // (mirar no cuenta)
        nota = va.revisar({{"raton", clic2}}, parar);                // (2 píxeles al lado: el mismo clic)
        const bool aviso_pronto = nota.empty();
        nota = va.revisar({{"raton", clic}}, parar);
        ver("acciones: aviso a la 3.ª vez seguida", aviso_pronto && contiene(nota, "[Notice]") && !parar);
        for (int i = 0; i < 5 && !parar; ++i) nota = va.revisar({{"raton", clic}}, parar);
        ver("acciones: se para a la 8.ª", parar && va.repetidas() == 8);
        VigiaAcciones vb;
        const jsonv a1 = {{"texto", "hola"}}, a2 = {{"teclas", "ctrl+z"}};
        for (int i = 0; i < 6; ++i) nota = vb.revisar({{"teclado", i % 2 ? a2 : a1}}, parar);
        ver("acciones: ir y volver entre dos se avisa", contiene(nota, "go back and forth"));
    }
    std::printf("%s\n", fallos ? "BUCLES MAL" : "BUCLES BIEN");
    return fallos ? 1 : 0;
}

// 🎨📁 Prueba de «archivos» y «generar»: carpetas, copiar, mover, borrar (a la papelera de Cece), binarios; imágenes
// dibujadas, PDF, vídeos, voz; y por API (si hay una API de prueba).  Lo que no se puede en este equipo (sin navegador,
// ffmpeg o voz) se salta.  Todo dentro de una carpeta temporal suya.
static int probar_generar_aqui(bool conservar) {
    AgenteEquipo ag;
    ag.ve_imagenes = false;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path() / ("cece-generar-prueba-" + id_aleatorio("", 6));
    fs::create_directories(dir, ec);
    ag.carpeta = dir;
    int fallos = 0;
    auto usar = [&](const char * h, const jsonv & a) { return ag.ejecutar(h, a).texto; };
    auto ver = [&](const std::string & que, bool bien, const std::string & r) {
        std::printf("%s %s%s\n", bien ? "✓" : "✗", que.c_str(), bien ? "" : (" · " + cortar(r, 300)).c_str());
        if (!bien) ++fallos;
    };
    auto saltar = [&](const std::string & que, const std::string & por_que) { std::printf("– %s (se salta: %s)\n", que.c_str(), por_que.c_str()); };
    auto empieza_con = [](const fs::path & f, const std::string & cab) {
        std::string t;
        return leer_archivo(f, t) && t.compare(0, cab.size(), cab) == 0;
    };
    // 📁 archivos
    std::string r = usar("archivos", {{"accion", "crear_carpeta"}, {"ruta", "a/b"}});
    ver("archivos: crear carpeta", fs::is_directory(dir / "a" / "b", ec), r);
    r = usar("escribir_archivo", {{"ruta", "a/b/x.bin"}, {"contenido", "AAEC/2hvbGE="}, {"base64", true}});
    std::string bin;
    ver("escribir_archivo: binario en base64", leer_archivo(dir / "a" / "b" / "x.bin", bin) && bin == std::string("\x00\x01\x02\xffhola", 8), r);
    r = usar("archivos", {{"accion", "copiar"}, {"ruta", "a"}, {"destino", "copia"}});
    ver("archivos: copiar una carpeta entera", fs::exists(dir / "copia" / "b" / "x.bin", ec), r);
    r = usar("archivos", {{"accion", "mover"}, {"ruta", "copia/b/x.bin"}, {"destino", "otra/y.bin"}});
    ver("archivos: mover y renombrar", fs::exists(dir / "otra" / "y.bin", ec) && !fs::exists(dir / "copia" / "b" / "x.bin", ec), r);
    r = usar("archivos", {{"accion", "info"}, {"ruta", "a"}});
    ver("archivos: info", contiene(r, "folder") && contiene(r, "KB"), r);
    r = usar("archivos", {{"accion", "borrar"}, {"ruta", "a"}});
    ver("archivos: borrar (va a la papelera de Cece)", !fs::exists(dir / "a", ec) && contiene(r, "papelera"), r);
    // (la regla de lo que no se borra, sin borrar nada)
    ver("archivos: no toca la raíz del disco, la carpeta personal ni la papelera",
        AgenteEquipo::intocable(dir.root_path()) && AgenteEquipo::intocable(AgenteEquipo::casa()) &&
            AgenteEquipo::intocable(AgenteEquipo::papelera()) && !AgenteEquipo::intocable(dir / "otra"),
        "");
    // 🎨 generar (con el navegador oculto)
    const bool hay_nav = !nav::buscar_navegador().empty();
    const bool hay_ff = generar::hay("ffmpeg");
    if (!hay_nav) saltar("generar: imágenes dibujadas, PDF y vídeos", "no hay Chrome, Edge, Chromium ni Brave");
    else {
        const std::string svg = "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 200 100'><rect width='200' height='100' fill='#2a6'/>"
                                "<circle cx='100' cy='50' r='40' fill='#fc0'/><text x='100' y='58' font-size='22' text-anchor='middle'>Cece</text></svg>";
        r = usar("generar", {{"tipo", "imagen"}, {"svg", svg}, {"ancho", 200}, {"alto", 100}, {"archivo", "dibujo.png"}});
        std::string png;
        const bool ok = leer_archivo(dir / "dibujo.png", png) && png.size() > 24 && png.compare(0, 8, "\x89PNG\r\n\x1a\n") == 0 &&
                        ((uint8_t) png[18] << 8 | (uint8_t) png[19]) == 200 && ((uint8_t) png[22] << 8 | (uint8_t) png[23]) == 100;
        ver("generar: imagen dibujada en SVG (PNG de 200x100)", ok, r);
        r = usar("generar", {{"tipo", "imagen"}, {"html", "<h1 style='color:#c00'>Hola</h1>"}, {"ancho", 320}, {"alto", 200}, {"archivo", "cartel.jpg"}});
        ver("generar: imagen dibujada en HTML (JPG)", empieza_con(dir / "cartel.jpg", "\xff\xd8"), r);
        r = usar("generar", {{"tipo", "pdf"}, {"html", "<h1>Informe</h1><p>Texto del informe.</p>"}, {"archivo", "informe"}});
        ver("generar: PDF de un HTML", empieza_con(dir / "informe.pdf", "%PDF"), r);
        if (!hay_ff) saltar("generar: vídeos", "no hay ffmpeg");
        else {
            const std::string anim = "<style>body{margin:0;background:#123}#b{width:60px;height:60px;background:#fc0;position:absolute;top:70px;"
                                     "animation:m 1s linear forwards}@keyframes m{from{left:0}to{left:260px}}</style><div id=b></div>"
                                     "<canvas id=c width=320 height=40></canvas><script>const x=document.getElementById('c').getContext('2d');"
                                     "function f(t){x.fillStyle='#fff';x.fillRect(0,0,t/1000*320,40);requestAnimationFrame(f)}requestAnimationFrame(f)</script>";
            r = usar("generar", {{"tipo", "video"}, {"html", anim}, {"segundos", 1}, {"fps", 10}, {"ancho", 320}, {"alto", 200}, {"archivo", "anim.mp4"}});
            ver("generar: vídeo de una animación HTML (MP4, 10 fotogramas)", fs::file_size(dir / "anim.mp4", ec) > 1000 && contiene(r, "10 frames"), r);
            r = usar("generar", {{"tipo", "video"}, {"imagenes", {"dibujo.png", "cartel.jpg"}}, {"segundos", 0.5}, {"ancho", 320}, {"alto", 200},
                                 {"archivo", "pase.gif"}});
            ver("generar: pase de imágenes (GIF)", empieza_con(dir / "pase.gif", "GIF8"), r);
        }
    }
    // 🔊 voz del sistema
    r = usar("generar", {{"tipo", "audio"}, {"texto", "Hola, soy Cece."}, {"motor", "local"}, {"archivo", "voz.wav"}});
    if (empieza(r, "ERROR") && (contiene(r, "no hay voz") || contiene(r, "ninguna voz"))) saltar("generar: voz del sistema", recortar(r));
    else ver("generar: voz del sistema (WAV)", empieza_con(dir / "voz.wav", "RIFF"), r);
    // ☁ por API (solo con una API de prueba: OPENAI_BASE_URL)
    if (entorno("OPENAI_BASE_URL").empty()) saltar("generar: por API", "sin API de prueba");
    else {
        r = usar("generar", {{"tipo", "imagen"}, {"descripcion", "un gato"}, {"motor", "api"}, {"proveedor", "openai"}, {"archivo", "gato"}});
        ver("generar: imagen por la API de OpenAI", empieza_con(dir / "gato.png", "\x89PNG") && contiene(r, "OpenAI"), r);
        r = usar("generar", {{"tipo", "imagen"}, {"descripcion", "un perro"}, {"motor", "api"}, {"proveedor", "google"}, {"ancho", 1280}, {"alto", 720},
                             {"archivo", "perro.png"}});
        ver("generar: imagen por la API de Google (16:9)", empieza_con(dir / "perro.png", "\x89PNG") && contiene(r, "Google"), r);
        r = usar("generar", {{"tipo", "audio"}, {"texto", "hola"}, {"motor", "api"}, {"archivo", "voz-api.mp3"}});
        ver("generar: voz por la API de OpenAI", fs::file_size(dir / "voz-api.mp3", ec) > 10 && contiene(r, "OpenAI"), r);
    }
    if (conservar) std::printf("(se queda en %s)\n", ruta_txt(dir).c_str());
    else fs::remove_all(dir, ec);  // (su carpeta temporal)
    std::printf("%s\n", fallos ? "GENERAR MAL" : "GENERAR BIEN");
    return fallos ? 1 : 0;
}

// 🗜 (para las pruebas) Usa «comprimir» una vez: __probar-comprimir CARPETA PEDIDO.json
static int probar_comprimir_aqui(const Args & a) {
    std::string t;
    if (a.sueltos.size() < 2 || !leer_archivo(ruta(a.sueltos[1]), t)) { std::printf("Uso: __probar-comprimir CARPETA PEDIDO.json\n"); return 1; }
    AgenteEquipo ag;
    ag.carpeta = ruta(a.sueltos[0]);
    const ResultadoEquipo r = ag.ejecutar("comprimir", jsonv::parse(t));
    std::printf("%s\n%s", r.texto.c_str(), r.hecho.empty() ? "" : ("HECHO " + ruta_txt(r.hecho.filename()) + "\n").c_str());
    return empieza(r.texto, "ERROR") ? 1 : 0;
}

// 👓 Prueba del OCR con una imagen: lo que lee, y si sale --espera TEXTO.
static int probar_ocr_aqui(const Args & a) {
    if (a.sueltos.empty()) { std::printf("Uso: __probar-ocr <imagen.png> [--espera TEXTO]\n"); return 1; }
    std::string err;
    const auto ls = vista::ocr_png(ruta(a.sueltos[0]), err);
    std::string todo;
    for (const auto & l : ls) {
        std::printf("«%s» (%d, %d, %dx%d)\n", l.texto.c_str(), l.x, l.y, l.ancho, l.alto);
        todo += minus(l.texto) + "\n";
    }
    if (!err.empty()) std::printf("OCR: %s\n", err.c_str());
    const std::string q = minus(a.str("--espera", ""));
    const bool bien = !ls.empty() && (q.empty() || contiene(todo, q));
    std::printf("%s\n", bien ? "OCR BIEN" : "OCR MAL");
    return bien ? 0 : 1;
}

static int cmd_bench(Args a, const Equipo & e) {
    fs::path archivo;
    std::string id;
    bool en_cat = false;
    const std::string n = a.sueltos.empty() ? "" : a.sueltos[0];
    Destino d;
    if (destino_de_texto(n.empty() ? cargar_config().value("modelo", "") : n, d)) {
        std::printf("%s✗ bench measures your computer; with %s by API the speed is its server's.%s\n", ROJO, d.prov->nombre, RESET);
        return 1;
    }
    if (!resolver_modelo(n, archivo, id, en_cat)) {
        const std::string falta = disco_que_falta(n);
        std::printf("%s✗ %s%s\n", ROJO, !falta.empty() ? falta.c_str() : n.empty() ? "Name a model or a .gguf file" : ("«" + n + "» isn't installed").c_str(), RESET);
        return 1;
    }
    const InfoModelo m = leer_gguf(archivo);
    if (!m.ok) { std::printf("%s✗ %s%s\n", ROJO, m.error.c_str(), RESET); return 1; }
    std::string err;
    if (!abrible(a, m, err)) { std::printf("%s✗ %s%s\n", ROJO, err.c_str(), RESET); return 1; }
    Opciones o = opciones_motor(a);
    const int n_prompt = std::max(1, (int) a.num("--prompt", 512)), n_gen = std::max(1, (int) a.num("--gen", 128));
    const int reps = std::clamp((int) a.num("--rep", 3), 1, 50);
    if (o.contexto_auto) o.contexto = 8192;  // (para medir no hace falta más; las medidas de siempre siguen valiendo)
    o.contexto_auto = false;
    o.contexto = std::max<uint32_t>(o.contexto, (uint32_t) (n_prompt + n_gen + 64));
    bool sin_medir = false;
    Plan plan = planificar_para(a, m, e, o, sin_medir);
    avisar_precision(a);
    instalar_ctrl_c();
    // (cada uno devuelve el código de salida, o -1 si no pudo cargar el modelo y le toca al siguiente)
    const auto con_magnitude = [&]() -> int {
        MotorMagnitude motor;
        if (!cargar_magnitude(motor, a, m, e, plan)) return -1;
        g_callado = true;
        const int r = medir_con(motor, a, n_prompt, n_gen, reps);
        g_callado = false;
        return r;
    };
    const auto con_ik = [&]() -> int {
        MotorIk motor;
        if (!cargar_ik(motor, a, m, e, plan)) return -1;
        g_callado = true;
        const int r = medir_con(motor, a, n_prompt, n_gen, reps);
        g_callado = false;
        return r;
    };
    if (usar_motor_fast(a, m)) {
        MotorFast motor;
        if (cargar_fast(motor, a, m, e, plan)) {
            g_callado = true;
            const int r = medir_con(motor, a, n_prompt, n_gen, reps);
            g_callado = false;
            return r;
        }
        sin_fast(a);
    }
    if (pide_fast(a)) { std::printf("%s✗ %s%s\n", ROJO, solo_fast(m).c_str(), RESET); return 1; }
    if (magnitude_por_sitio(a, m, true)) {
        if (const int r = con_magnitude(); r >= 0) return r;
        a.v["--magnitude"] = "no";
    } else if (no_cabe_ni_con_magnitude(a, m)) a.v["--magnitude"] = "no";
    if (usar_motor_cece(a, m)) {
        MotorCece motor;
        if (motor.cargar(m, plan, err, opciones_cece(a, &m, &e))) {
            std::printf("\n%s🧠 Own engine:%s %s\n", NEGRITA, RESET, motor.descripcion().c_str());
            if (!motor.aviso_memoria().empty()) std::printf("   %s⚠ %s%s\n", AMARILLO, motor.aviso_memoria().c_str(), RESET);
            contar_lector(motor);
            if (a.tiene("--a-la-vez")) return medir_a_la_vez(motor, a, e, id.empty() ? ruta_txt(archivo.stem()) : id, n_prompt, n_gen);
            const int r = medir_con(motor, a, n_prompt, n_gen, reps, velocidad::clave(m));
            if (!motor.estadisticas().empty()) std::printf("   %s%s%s\n", TENUE, motor.estadisticas().c_str(), RESET);
            return r;
        }
        std::printf("%s⚠ %s → going on with %s%s\n", AMARILLO, err.c_str(), nombre_motor_local(a, m), RESET);
        err.clear();
        if (magnitude_disponible() && magnitude_sabe(m.arch) && minus(a.str("--magnitude", "auto")) != "no")
            if (const int r = con_magnitude(); r >= 0) return r;
        if (ik_servidor_disponible())
            if (const int r = con_ik(); r >= 0) return r;
    } else {
        bool probar_ik = usar_motor_ik(a, m);
        if (usar_motor_magnitude(a, m)) {
            if (const int r = con_magnitude(); r >= 0) return r;
            probar_ik = ik_tras_magnitude(a, m);
        }
        if (probar_ik)
            if (const int r = con_ik(); r >= 0) return r;
    }
    if (sin_medir) plan = planificar(m, e, o);  // ahora sí lo ejecuta llama.cpp: con sus medidas
    imprimir_plan(m, e, plan);
    Motor motor;
    if (!motor.cargar(m, plan, err)) { std::printf("%s✗ %s%s\n", ROJO, err.c_str(), RESET); return 1; }
    if (!motor.aviso_especulativa().empty()) std::printf("   %s⚠ %s%s\n", AMARILLO, motor.aviso_especulativa().c_str(), RESET);
    return medir_con(motor, a, n_prompt, n_gen, reps);
}

// 🚦 Escalado: N conversaciones a la vez con el lote continuo (bench --a-la-vez 1,2,4,8).  Lo apunta en el perfil de
// rendimiento del equipo (rendimiento.json), que usan «servir» y el panel.
static int medir_a_la_vez(MotorCece & motor, const Args & a, const Equipo & e, const std::string & id, int n_prompt, int n_gen) {
    std::vector<int> ns;
    for (const auto & t : partir(a.str("--a-la-vez", "1,2,4"), ',')) {
        const int n = std::atoi(t.c_str());
        if (n >= 1 && n <= 64) ns.push_back(n);
    }
    if (ns.empty()) ns = {1, 2, 4};
    std::sort(ns.begin(), ns.end());
    ns.erase(std::unique(ns.begin(), ns.end()), ns.end());
    motor.muestreo.temp = 0; motor.muestreo.temp_usuario = true;
    motor.muestreo.semilla = 42;
    motor.muestreo.ignorar_fin = true;
    motor.rehacer_muestreo();
    std::string aviso;
    if (ns.back() >= 2 && !motor.activar_lote(ns.back(), aviso)) { std::printf("%s✗ this model doesn't support continuous batching%s\n", ROJO, RESET); return 1; }
    if (!aviso.empty()) std::printf("   %s⚠ %s%s\n", AMARILLO, aviso.c_str(), RESET);
    // Un texto de unos n_prompt tokens, distinto desde el principio en cada conversación (así no se comparte nada).
    auto prompt = [&](int i) {
        std::string t = fmt("Conversación %d. ", i);
        static const char * kPal[] = {"rio", "montaña", "lluvia", "faro", "tren", "jardín", "reloj", "puente", "nube", "barco"};
        for (int k = 0; motor.tokens_de(t) < n_prompt; ++k) t += std::string(kPal[(k * 7 + i * 3) % 10]) + " ";
        return t;
    };
    std::printf("\n%s🚦 Scaling%s · prompt ≈%d tokens · generates %d per chat\n", NEGRITA, RESET, n_prompt, n_gen);
    std::printf("   %-10s %14s %18s %14s %12s\n", "a la vez", "total tok/s", "per chat", "1.er token", "x de 1");
    nlohmann::json filas = nlohmann::json::object();
    double base = 0;
    g_callado = true;
    for (int n : ns) {
        if (g_parar.load()) break;
        std::vector<Respuesta> rs((size_t) n);
        std::vector<double> primero((size_t) n, 0);
        std::vector<std::thread> hs;
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < n; ++i)
            hs.emplace_back([&, i] {
                bool visto = false;
                DestinoTrozo d = [&](const std::string & s, bool) {
                    if (!visto && !s.empty()) {
                        visto = true;
                        primero[(size_t) i] = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                    }
                    return true;
                };
                g_destino = &d;
                g_conversacion = 0x5eed0000ULL + (uint64_t) (n * 100 + i);
                int olv = 0;
                rs[(size_t) i] = n >= 2 || motor.en_lote() ? motor.responder_lote({{"user", prompt(i), ""}}, "", NivelPensar{}, n_gen, olv)
                                                           : motor.responder({{"user", prompt(i), ""}}, "", NivelPensar{}, n_gen, olv);
                g_destino = nullptr;
            });
        for (auto & h : hs) h.join();
        const double seg = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        int tokens = 0;
        double por = 0, pri = 0;
        for (int i = 0; i < n; ++i) {
            if (!rs[(size_t) i].error.empty()) { g_callado = false; std::printf("%s✗ %s%s\n", ROJO, rs[(size_t) i].error.c_str(), RESET); return 1; }
            tokens += rs[(size_t) i].tokens;
            por += rs[(size_t) i].tok_s / n;
            pri = std::max(pri, primero[(size_t) i]);
        }
        const double total = tokens / std::max(seg, 1e-9);
        if (base <= 0) base = total / n;  // (lo que da una sola)
        std::printf("   %-10d %14.1f %18.1f %12.2f s %11.2fx\n", n, total, por, pri, total / std::max(base, 1e-9));
        std::fflush(stdout);
        filas[std::to_string(n)] = {{"total_tok_s", std::round(total * 10) / 10}, {"por_conversacion_tok_s", std::round(por * 10) / 10},
                                    {"primer_token_s", std::round(pri * 1000) / 1000}};
    }
    g_callado = false;
    const auto lo = motor.estadisticas_lote();
    if (lo.pasos) std::printf("   %sbatch: %.2f chats per step on average · %d at most%s\n", TENUE, lo.juntos_medio(), lo.max_juntos, RESET);
    // Al perfil del equipo.
    const fs::path f = carpeta_usuario() / "rendimiento.json";
    std::string t;
    nlohmann::json j = leer_archivo(f, t) ? nlohmann::json::parse(t, nullptr, false) : nlohmann::json::object();
    if (!j.is_object()) j = nlohmann::json::object();
    j["equipo"] = firma_equipo(e);
    if (!j["modelos"].is_object()) j["modelos"] = nlohmann::json::object();
    if (!j["modelos"][id].is_object()) j["modelos"][id] = nlohmann::json::object();
    j["modelos"][id]["a_la_vez"] = filas;
    j["modelos"][id]["a_la_vez_medido"] = ahora();
    escribir_archivo(f, j.dump(2));
    std::printf("   %s✓ Written in %s%s\n", TENUE, ruta_txt(f).c_str(), RESET);
    return 0;
}

// (`modelo`: para apuntar la velocidad del motor propio; los que van aparte se la apuntan ellos)
template <class M> static int medir_con(M & motor, const Args & a, int n_prompt, int n_gen, int reps, const std::string & modelo) {
    motor.muestreo.temp = (float) a.num("--temp", 0.0); motor.muestreo.temp_usuario = true;  // voraz: el texto es el mismo con y sin especulativa
    motor.muestreo.semilla = 42;
    motor.muestreo.ignorar_fin = true;
    motor.rehacer_muestreo();
    std::printf("\n%s⏱️  Bench%s · prompt %d tokens · generates %d · %d runs · speculative %s\n", NEGRITA, RESET, n_prompt,
                n_gen, reps, motor.especulativa() ? "yes" : "no");
    std::printf("   %-4s %14s %14s %14s %18s %10s\n", "rep", "read tok/s", "write tok/s", "guessed", "fingerprint", "reader");
    double sl = 0, sg = 0;
    int ok = 0;
    for (int i = 0; i < reps && !g_parar.load(); ++i) {
        const Respuesta r = motor.medir(n_prompt, n_gen, a.tiene("--repetitivo"));
        if (!r.error.empty() && r.tokens == 0) { std::printf("%s✗ %s%s\n", ROJO, r.error.c_str(), RESET); return 1; }
        std::printf("   %-4d %14.1f %14.1f %14s %18llx %10s\n", i + 1, r.lectura_tok_s, r.tok_s,
                    r.propuestos ? fmt("%d/%d", r.aceptados, r.propuestos).c_str() : "-", (unsigned long long) r.huella,
                    r.lector.empty() ? "-" : r.lector.c_str());
        std::fflush(stdout);
        sl += r.lectura_tok_s;
        sg += r.tok_s;
        velocidad::apuntar(modelo, "cece", r.tok_s, r.tokens);
        ++ok;
    }
    if (ok > 0) std::printf("   %smean%s %13.1f %14.1f\n", NEGRITA, RESET, sl / ok, sg / ok);
    return 0;
}

// 🔎 Gráficas y controladores: qué hay, si Vulkan las ve y, si falta algo, ofrecer el controlador recomendado.
static int cmd_graficas() {
    std::printf("\n%s🔎 Graphics cards and drivers%s\n", NEGRITA, RESET);
    std::string err;
    const auto vk = nucleo::listar_gpus_vulkan(&err);
    if (vk.empty()) std::printf("  Vulkan: %s\n", err.c_str());
    for (const auto & g : vk)
        std::printf("  Vulkan %d: %s · %s · %.1f GB · %s %s\n", g.indice, g.nombre.c_str(),
                    g.discreta ? "dedicada" : g.integrada ? "integrada" : g.software ? "software (CPU)" : "otra", g.vram / 1073741824.0,
                    g.driver.c_str(), g.info_driver.c_str());
    const auto est = revisar_graficas();
    if (est.empty()) std::printf("  The system reports no dedicated or integrated graphics card.\n");
    ofrecer_controladores(est, true);
    json c = cargar_config();
    c.erase("graficas_ok");
    guardar_config(c);
    std::printf("\n  To choose which one the AI uses: %scece gpu%s\n", CIAN, RESET);
    return 0;
}

// Al arrancar: si la lista de gráficas/controladores cambió (o la última vez había un problema), se revisa.
static void revisar_al_arrancar() {
    std::string err, firma;
    for (const auto & g : nucleo::listar_gpus_vulkan(&err))
        if (!g.software) firma += g.nombre + "|" + std::to_string(g.version_driver) + ";";
    if (firma.empty()) firma = "sin-vulkan";
    json c = cargar_config();
    if (c.value("graficas_ok", std::string()) == firma) return;
    const auto est = revisar_graficas();
    bool problemas = false;
    for (const auto & x : est) problemas |= !x.problema.empty();
    if (problemas) {
        std::printf("\n%s🔎 Graphics cards%s\n", NEGRITA, RESET);
        ofrecer_controladores(est, false);
    } else {
        c["graficas_ok"] = firma;
        guardar_config(c);
    }
}

// ------------------------------------------------------------------ perfiles de equipo (16-32, 5090-128)
static std::string tamano_gb(double g) { return g >= 100 ? fmt("%.0f GB", g) : fmt("%.1f GB", g); }

static void imprimir_estimacion(const PerfilEquipo & p, const ModeloPerfil & m, const char * cuant, const Estimacion & e) {
    std::printf("   %s with %s: ≈ %.0f tok/s writing · ≈ %.0f tok/s reading the prompt", m.nombre.c_str(), cuant, e.escribir, e.leer);
    if (p.obj_escribir > 0 || p.obj_leer > 0)
        std::printf("  %s(target %.0f / %.0f)%s", cumple_objetivo(p, e) ? VERDE : AMARILLO, p.obj_escribir, p.obj_leer, RESET);
    std::printf("\n");
}

// ------------------------------------------------------------------ 🐙 plugins de GitHub
static bool preguntar_no(const std::string & q, const Args & a) {  // (Enter es que no)
    if (a.tiene("--si")) return true;
    std::printf("%s [y/N] ", q.c_str());
    std::fflush(stdout);
    std::string r;
    leer_linea(r);
    r = minus(recortar(r));
    return r == "y" || r == "yes" || r == "s" || r == "si" || r == "sí";
}

static void contar_repo(const json & f) {
    const std::string lic = f.value("licencia", ""), v = f.value("version", "");
    std::printf("   %s%s%s · %s%s · license: %s · %s\n", TENUE, f.value("repo", "").c_str(), v.empty() ? "" : (" " + v).c_str(), f.value("commit", "").substr(0, 7).c_str(),
                f.value("dentro", "").empty() ? "" : (" · " + f.value("dentro", "")).c_str(), lic.empty() ? "it doesn't say" : lic.c_str(), gb(f.value("bytes", (uint64_t) 0)).c_str());
    std::printf("   Brings: %s%s\n", repos::cuenta(f).c_str(), RESET);
}

// Lo que ejecuta programas se pregunta aparte: primero sus herramientas y luego cada servidor MCP.
static void permisos_repo(const repos::Puesto & p, const Args & a) {
    if (p.ficha.contains("plugins") && !p.ficha["plugins"].empty() && !repos::permitido(p)) {
        std::printf("\n   %s⚠ It has tools that run programs on this computer, with your permissions:%s\n", AMARILLO, RESET);
        for (const auto & x : p.ficha["plugins"])
            for (const auto & h : x["herramientas"]) {
                std::string e;
                for (const auto & c : h["ejecuta"]) e += (e.empty() ? "" : " · ") + c.get<std::string>();
                std::printf("     %s: %s%s%s\n", h["nombre"].is_string() ? h["nombre"].get<std::string>().c_str() : "?", TENUE, e.c_str(), RESET);
            }
        std::printf("     Its files are in %s\n", ruta_txt(p.dir / "archivos").c_str());
        if (preguntar_no("   Let the AI use them? Only if you trust who made it (it still asks you before each use)", a)) (void) repos::permitir(p, true);
        else std::printf("   %sThey stay off. To allow them: cece plugins allow %s%s\n", TENUE, p.nombre.c_str(), RESET);
    }
    if (!p.ficha.contains("mcp")) return;
    const json ya = ClienteMCP::configuracion()["mcpServers"];
    for (const auto & [n, x] : p.ficha["mcp"].items()) {
        if (ya.contains(n)) continue;
        std::printf("\n   %s⚠ It suggests the MCP server «%s», a program that would run on this computer:%s\n     %s\n", AMARILLO, n.c_str(), RESET, repos::orden_mcp(x).c_str());
        if (!preguntar_no("   Add it?", a)) continue;
        std::vector<std::string> v;
        std::string err;
        if (ClienteMCP::uno().anadir(nlohmann::json({{n, x}}), n, v, err)) std::printf("   %s✓ %s added%s\n", VERDE, n.c_str(), RESET);
        else std::printf("   %s✗ %s%s\n", ROJO, err.c_str(), RESET);
    }
}

static int instalar_repo(const std::string & url, const Args & a) {
    nlohmann::json f;
    std::string err;
    std::printf("🐙 %s\n", limpiar_pegado(url).c_str());
    std::fflush(stdout);
    uint64_t dicho = 0;
    instalar_ctrl_c();
    const repos::Resultado r = repos::poner(url, f, err, [&](uint64_t va) {
        if (g_color && va / 100000 != dicho / 100000) { dicho = va; std::printf("\r   ⬇ %.1f MB ", (double) va / 1e6); std::fflush(stdout); }
        return !hay_que_parar();
    });
    if (dicho) std::printf("\r\x1b[K");
    if (r == repos::Resultado::Mal) { std::printf("%s✗ %s%s\n", ROJO, err.c_str(), RESET); return 1; }
    const std::string n = f.value("nombre", "");
    if (r == repos::Resultado::YaEstaba) { std::printf("%s✓ %s is already up to date%s\n", VERDE, n.c_str(), RESET); return 0; }
    std::printf("%s✓ %s is ready%s\n", VERDE, n.c_str(), RESET);
    contar_repo(f);
    if (f.value("ganchos", false)) std::printf("   %sIts hooks (programs that run by themselves) aren't used.%s\n", TENUE, RESET);
    const auto todos = repos::instalados();
    if (const auto * p = repos::buscar(todos, n)) permisos_repo(*p, a);
    if (f.value("skills", 0) + f.value("agentes", 0) + f.value("comandos", 0) > 0) {
        const std::string ej = f.contains("ejemplos") && !f["ejemplos"].empty() ? f["ejemplos"][0].get<std::string>() : "name";
        std::printf("\n   The AI looks for the skill that fits by itself. To choose one: type %s/%s what you want%s in the chat.\n   To look for one: %scece plugins skills WORDS%s\n", CIAN, ej.c_str(), RESET, CIAN, RESET);
    }
    return 0;
}

static int cmd_plugins_github(const std::string & sub, const Args & a) {
    const std::string n = a.sueltos.size() > 1 ? a.sueltos[1] : "";
    const auto v = repos::instalados();
    if (sub == "instalar") {
        if (n.empty()) { std::printf("Usage: cece plugins install https://github.com/OWNER/REPO\n"); return 1; }
        return instalar_repo(n, a);
    }
    if (sub == "actualizar") {
        if (v.empty()) { std::printf("There are no GitHub plugins. Install one: cece plugins install https://github.com/OWNER/REPO\n"); return n.empty() ? 0 : 1; }
        int mal = 0;
        bool alguno = false;
        for (const auto & p : v) {
            if (!n.empty() && repos::buscar({p}, n) == nullptr) continue;
            alguno = true;
            mal += instalar_repo(repos::su_url(p), a);
        }
        if (!alguno) { std::printf("%s✗ There's no GitHub plugin «%s»%s\n", ROJO, n.c_str(), RESET); return 1; }
        return mal ? 1 : 0;
    }
    if (sub == "permitir") {
        const auto * p = repos::buscar(v, n);
        if (!p) { std::printf("%s✗ There's no GitHub plugin «%s»%s\n", ROJO, n.c_str(), RESET); return 1; }
        permisos_repo(*p, a);
        return 0;
    }
    // skills: buscar entre todas, o leer una entera
    std::string q, err;
    for (size_t i = 1; i < a.sueltos.size(); ++i) q += (i > 1 ? " " : "") + a.sueltos[i];
    if (!repos::hay()) { std::printf("There are no skills yet. Install a plugin that has them: cece plugins install https://github.com/OWNER/REPO\n"); return 1; }
    if (a.sueltos.size() == 2) {
        const json una = repos::recetas("recetas.leer", {{"nombre", q}}, err);
        if (una.is_object()) { std::printf("%s\n", una.value("texto", "").c_str()); return 0; }
    }
    const json r = q.empty() ? repos::recetas("recetas.lista", {}, err) : repos::recetas("recetas.buscar", {{"texto", q}, {"max", 15}}, err);
    if (!r.is_object()) { std::printf("%s✗ %s%s\n", ROJO, err.c_str(), RESET); return 1; }
    for (const auto & x : r["recetas"])
        std::printf("  %s/%s%s %s%s%s\n", CIAN, x.value("entero", "").c_str(), RESET, TENUE, cortar(x.value("descripcion", ""), 110).c_str(), RESET);
    std::printf("\n%d of %d. To use one in the chat: /name what you want · to read it: cece plugins skills NAME\n", (int) r["recetas"].size(), r.value("total", 0));
    return 0;
}

// ------------------------------------------------------------------ plugins (herramientas de la IA, en cualquier lenguaje)
static int cmd_plugins(const Args & a) {
    const std::string sub = a.sueltos.empty() ? "lista" : minus(a.sueltos[0]);
    if (sub == "instalar" || sub == "actualizar" || sub == "permitir" || sub == "skills") return cmd_plugins_github(sub, a);
    // (la URL suelta también vale, y «add URL»)
    if (contiene(sub, "github.com/")) return instalar_repo(a.sueltos[0], a);
    if (sub == "add" && a.sueltos.size() == 2 && contiene(minus(a.sueltos[1]), "github.com/")) return instalar_repo(a.sueltos[1], a);
    if (sub == "lista" || sub == "ver" || sub == "todos") {
        auto v = cargar_plugins(true);
        {
            const auto no = plugins_apagados();
            v.erase(std::remove_if(v.begin(), v.end(), [&](const HerramientaPlugin & h) { return std::find(no.begin(), no.end(), h.plugin) != no.end(); }), v.end());
        }
        std::printf("\n%s🔌 AI plugins%s %s(%s)%s\n", NEGRITA, RESET, TENUE, ruta_txt(carpeta_plugins()).c_str(), RESET);
        std::string ultimo;
        int no = 0;
        for (const auto & h : v) {
            if (h.plugin != ultimo) { std::printf("\n  %s%s%s\n", NEGRITA, h.plugin.c_str(), RESET); ultimo = h.plugin; }
            if (h.falta.empty())
                std::printf("   %s✓ %-16s%s %s%s%s · %s\n", VERDE, h.nombre.c_str(), RESET, TENUE, h.lenguajes().c_str(), RESET, h.descripcion.c_str());
            else {
                ++no;
                std::printf("   %s✗ %-16s%s %s%s%s · missing %s\n", AMARILLO, h.nombre.c_str(), RESET, TENUE, h.lenguajes().c_str(), RESET, h.falta.c_str());
            }
        }
        const auto apagados = plugins_apagados();
        for (const auto & x : apagados) std::printf("\n   %s○ %s: off (cece plugins on %s)%s", TENUE, x.c_str(), x.c_str(), RESET);
        const auto de_github = repos::instalados();
        if (!de_github.empty()) std::printf("\n\n  %sFrom GitHub%s\n", NEGRITA, RESET);
        for (const auto & p : de_github)
            std::printf("   %s %-16s %s%s · %s%s\n", std::find(apagados.begin(), apagados.end(), p.nombre) == apagados.end() ? "●" : "○", p.nombre.c_str(), TENUE, p.ficha.value("repo", "").c_str(),
                        repos::cuenta(p.ficha).c_str(), RESET);
        const json otros = ClienteMCP::uno().estado(false);
        if (!otros.empty()) std::printf("\n  %sMade by others (MCP)%s\n", NEGRITA, RESET);
        for (const auto & x : otros) std::printf("   %s %-16s %s%s%s\n", x.value("activo", false) ? "●" : "○", x.value("nombre", "").c_str(), TENUE, x.value("orden", "").c_str(), RESET);
        std::printf("\n   %d tools ready%s. Make yours: %scece-local-ai-run plugins new NAME --lenguajes python,javascript%s\n",
                    (int) v.size() - no, no ? fmt(", %d without their language installed", no).c_str() : "", CIAN, RESET);
        std::printf("   Install one from GitHub: %scece plugins install https://github.com/OWNER/REPO%s\n", CIAN, RESET);
        std::printf("   or on the web: %shttps://cece131015-ctrl.github.io/cece-local-ai-run/plugins.html%s\n", CIAN, RESET);
        return 0;
    }
    if (sub == "lenguajes") {
        const nlohmann::json L = lenguajes_plugins();
        std::printf("\n%s🧩 Languages for plugins%s (they can be mixed in a chain of steps)\n\n", NEGRITA, RESET);
        for (const auto & [k, x] : L.items()) {
            std::string necesita;
            const bool ok = lenguaje_disponible(x, necesita);
            std::printf("   %s%s %-11s%s %-20s %s%s%s\n", ok ? VERDE : TENUE, ok ? "✓" : "·", k.c_str(), RESET, x.value("nombre", "").c_str(), TENUE,
                        ok ? ("with " + necesita).c_str() : ("missing " + (necesita.empty() ? std::string("Windows") : necesita)).c_str(), RESET);
        }
        std::printf("\n   Any other works too: put its command in «comando» in plugin.json.\n");
        return 0;
    }
    if (sub == "on" || sub == "off" || sub == "add" || sub == "remove" || sub == "quitar") {  // 🔌 poner, quitar, encender y apagar
        auto & c = ClienteMCP::uno();
        const std::string n = a.sueltos.size() > 1 ? a.sueltos[1] : "";
        std::string err;
        bool ok = false;
        const json otros = ClienteMCP::configuracion()["mcpServers"];
        if (n.empty()) {
            std::printf("Usage: cece plugins on|off|remove NAME · cece plugins install https://github.com/OWNER/REPO · cece plugins add NAME [COMMAND ARGUMENTS…]\n\nReady to add:\n");
            for (const auto & p : plugins_conocidos()) std::printf("  %s%-16s%s %s %s(%s)%s\n", CIAN, p.id, RESET, p.descripcion, TENUE, p.de, RESET);
            return 1;
        }
        if (sub == "on" || sub == "off") {
            if (otros.contains(n)) ok = c.cambiar(n, sub == "on");
            else {
                for (const auto & h : cargar_plugins(true)) ok = ok || h.plugin == n;
                for (const auto & p : repos::instalados()) ok = ok || p.nombre == n;
                if (ok) ok = plugin_encender(n, sub == "on");
            }
        } else if (sub == "add") {
            if (a.sueltos.size() > 2) {
                json x = {{"command", a.sueltos[2]}, {"args", json::array()}};
                for (size_t i = 3; i < a.sueltos.size(); ++i) x["args"].push_back(a.sueltos[i]);
                std::printf("%s⚠ A plugin runs on this computer with your permissions: add it only if you trust who made it.%s\n", AMARILLO, RESET);
                if (!preguntar("Add «" + n + "»?", a)) return 1;
                std::vector<std::string> v;
                ok = c.anadir(x, n, v, err);
            } else {
                std::string secreto;
                for (const auto & p : plugins_conocidos()) if (n == p.id && *p.variable) secreto = entorno(p.variable);
                ok = c.anadir_conocido(n, secreto, err);
            }
        } else {
            const auto v = repos::instalados();
            const auto * p = otros.contains(n) ? nullptr : repos::buscar(v, n);
            ok = p ? repos::quitar(*p) : c.quitar(n);
        }
        if (!ok) { std::printf("%s✗ %s%s\n", ROJO, err.empty() ? ("there's no plugin «" + n + "» (or it can't be removed, only switched off)").c_str() : err.c_str(), RESET); return 1; }
        std::printf("%s✓ %s: %s%s\n", VERDE, n.c_str(), sub == "on" ? "on" : sub == "off" ? "off" : sub == "add" ? "added" : "removed", RESET);
        return 0;
    }
    if (sub == "carpeta") {
        std::error_code ec;
        fs::create_directories(carpeta_plugins(), ec);
        std::printf("%s\n", ruta_txt(carpeta_plugins()).c_str());
        return 0;
    }
    if (sub == "restaurar") {
        const int n = instalar_plugins_de_serie(true);
        std::printf("%s✓ Built-in plugins reset%s (%d file%s written%s).\n", VERDE, RESET, n, n == 1 ? "" : "s", n == 1 ? "" : "s");
        return 0;
    }
    if (sub == "nuevo" || sub == "crear") {
        if (a.sueltos.size() < 2) {
            std::printf("Usage: cece-local-ai-run plugins new <name> [--lenguajes python,javascript,...] [--descripcion \"...\"]\n"
                        "     (see the languages with: cece-local-ai-run plugins lenguajes)\n");
            return 1;
        }
        std::vector<std::string> ls;
        for (const auto & x : partir(minus(a.str("--lenguajes", a.str("--lenguaje", ""))), ',')) if (!recortar(x).empty()) ls.push_back(recortar(x));
        if (ls.empty()) {  // el primero que haya en este equipo
            const nlohmann::json L = lenguajes_plugins();
            for (const char * c : {"python", "javascript", "powershell", "bash"}) {
                std::string n;
                if (L.contains(c) && lenguaje_disponible(L[c], n)) { ls.push_back(c); break; }
            }
            if (ls.empty()) ls.push_back("python");
        }
        std::vector<fs::path> creados;
        std::string err;
        if (!crear_plugin(minus(a.sueltos[1]), ls, a.str("--descripcion", ""), creados, err)) {
            std::printf("%s✗ %s%s\n", ROJO, err.c_str(), RESET);
            return 1;
        }
        std::printf("%s✓ Plugin created%s in %s\n", VERDE, RESET, ruta_txt(creados.front().parent_path()).c_str());
        for (const auto & f : creados) std::printf("   %s\n", ruta_txt(f.filename()).c_str());
        std::string herramienta = minus(a.sueltos[1]);
        std::replace(herramienta.begin(), herramienta.end(), '-', '_');
        std::printf("\n   1. Edit the files (and the description in plugin.json: the AI reads it to decide when to use it).\n"
                    "   2. Test it:  %scece-local-ai-run plugins test %s texto=hola%s\n"
                    "   3. In the chat the AI already has it (it asks you before using it).\n",
                    CIAN, herramienta.c_str(), RESET);
        return 0;
    }
    if (sub == "probar" || sub == "ejecutar") {
        if (a.sueltos.size() < 2) { std::printf("Usage: cece-local-ai-run plugins test <tool> [key=value ...] ['{\"json\":1}']\n"); return 1; }
        const auto v = cargar_plugins(true);
        LlamadaPlugin ll;
        ll.nombre = a.sueltos[1];
        for (size_t i = 2; i < a.sueltos.size(); ++i) {
            const std::string & x = a.sueltos[i];
            if (!x.empty() && x[0] == '{') {
                try { ll.args.update(nlohmann::json::parse(x)); } catch (const std::exception & e) { std::printf("%s✗ Invalid JSON: %s%s\n", ROJO, e.what(), RESET); return 1; }
                continue;
            }
            const size_t eq = x.find('=');
            if (eq == std::string::npos) { ll.args["texto"] = ll.args.value("texto", "") + (ll.args.contains("texto") ? " " : "") + x; continue; }
            const std::string k = x.substr(0, eq), val = x.substr(eq + 1);
            char * fin = nullptr;
            const double num = std::strtod(val.c_str(), &fin);
            if (!val.empty() && fin && *fin == 0) ll.args[k] = num == (long long) num ? nlohmann::json((long long) num) : nlohmann::json(num);
            else ll.args[k] = val;
        }
        const HerramientaPlugin * h = plugins_buscar(v, ll.nombre);
        if (!h) { std::printf("%s✗ There's no tool «%s».%s See them with: cece-local-ai-run plugins\n", ROJO, ll.nombre.c_str(), RESET); return 1; }
        std::printf("%s▶ %s %s (%s)%s\n", TENUE, h->nombre.c_str(), ll.args.dump().c_str(), h->lenguajes().c_str(), RESET);
        const std::string r = plugins_ejecutar(v, ll);
        std::printf("%s\n", r.c_str());
        return empieza(r, "error") ? 1 : 0;
    }
    std::printf("Usage: cece-local-ai-run plugins [list | install GITHUB_URL | update [NAME] | remove NAME | on NAME | off NAME | allow NAME | skills [WORDS] | new NAME | test TOOL | lenguajes | carpeta | restaurar]\n");
    return 1;
}

static int cmd_perfil(const Args & a) {
    const std::vector<PerfilEquipo> todos = perfiles_de_serie();
    if (a.sueltos.empty()) {
        std::printf("\n%s🎯 Hardware profiles%s %s(estimates; use «profile ID» for the detail and --hardware-profile ID to use it)%s\n", NEGRITA, RESET, TENUE, RESET);
        for (const auto & p : todos) {
            const ModeloPerfil * m = modelo_perfil(p.modelo);
            if (!m) continue;
            Estimacion e;
            const std::string c = cuant_recomendada(p, *m, &e);
            std::printf("\n  %s%s%s · %s\n", CIAN, p.id.c_str(), RESET, p.nombre.c_str());
            imprimir_estimacion(p, *m, c.c_str(), e);
        }
        std::printf("\n");
        return 0;
    }
    const PerfilEquipo * p = buscar_perfil(a.sueltos[0]);
    if (!p) {
        std::printf("%s✗ I don't know the profile «%s».%s Profiles:", ROJO, a.sueltos[0].c_str(), RESET);
        for (const auto & x : todos) std::printf(" %s", x.id.c_str());
        std::printf("\n");
        return 1;
    }
    const ModeloPerfil * m = modelo_perfil(p->modelo);
    if (!m) return 1;
    std::printf("\n%s🎯 Profile %s%s · %s\n   %s%s%s\n", NEGRITA, p->id.c_str(), RESET, p->nombre.c_str(), TENUE, p->resumen.c_str(), RESET);
    std::printf("   Model: %s%s%s (%.0fB parameters, %.1fB active per token) · context %d\n", NEGRITA, m->nombre.c_str(), RESET, m->total, m->activos, p->contexto);
    if (p->obj_escribir > 0 || p->obj_leer > 0)
        std::printf("   Goal: write %.0f tok/s · read the prompt %.0f tok/s\n", p->obj_escribir, p->obj_leer);
    std::printf("\n   %-8s %8s %9s %8s %8s %10s %9s\n", "cuant", "tamaño", "gráfica", "RAM", "SSD", "escribir", "leer");
    const std::string reco = cuant_recomendada(*p, *m);
    for (const auto & c : cuants_perfil()) {
        const Estimacion e = estimar_perfil(*p, *m, c.bits, p->contexto);
        const bool ok = cumple_objetivo(*p, e);
        std::printf("   %-8s %8s %9s %8s %8s %s%7.1f t/s %6.0f t/s%s%s\n", c.nombre, tamano_gb(e.bytes_total).c_str(), tamano_gb(e.en_gpu).c_str(),
                    tamano_gb(e.en_ram).c_str(), tamano_gb(e.en_ssd).c_str(),
                    e.no_cabe ? ROJO : (ok ? VERDE : ""), e.escribir, e.leer, RESET,
                    reco == c.nombre ? "  ◀ recommended" : "");
    }
    Estimacion er;
    cuant_recomendada(*p, *m, &er);
    std::printf("\n");
    if (p->obj_escribir > 0 || p->obj_leer > 0) {
        if (cumple_objetivo(*p, er)) std::printf("   %s✓ The goal is reached with %s%s (the best quality one that does).\n", VERDE, reco.c_str(), RESET);
        else std::printf("   %s✗ No quantization reaches the goal on this computer.%s\n", ROJO, RESET);
        // ¿cuánta RAM haría falta con el formato original de calidad?
        const double calidad = std::string(m->id) == "gpt-oss-120b" ? 4.25 : 4.85;
        if (!cumple_objetivo(*p, estimar_perfil(*p, *m, calidad, p->contexto))) {
            for (double ram : {48.0, 64.0, 96.0, 128.0, 192.0, 256.0}) {
                PerfilEquipo q = *p;
                q.ram = ram;
                if (cumple_objetivo(q, estimar_perfil(q, *m, calidad, p->contexto))) {
                    std::printf("   With the best quality format (%.2f bits) it would need ≈ %.0f GB of RAM (or a bigger graphics card).\n", calidad, ram);
                    break;
                }
            }
        }
    } else {
        std::printf("   tok/s to expect with %s%s%s: ≈ %.1f writing · ≈ %.0f reading. Bottleneck: %s.\n", NEGRITA, reco.c_str(), RESET, er.escribir, er.leer, cuello_txt(er.cuello).c_str());
    }
    if (a.tiene("--prompt")) {   // plan de trozos para un prompt de N tokens
        const int64_t n = (int64_t) a.num("--prompt", 4096), cap = a.tiene("--lote") ? (int64_t) a.num("--lote", 2048) : 2048;
        const auto pc = prefill::one_card_chunks(n, cap, true, 512);
        const auto lista = prefill::chunk_list(n, pc.first, pc.second);
        std::printf("   Plan: prompt of %lld tokens → %zu chunks (chunk %lld%s):", (long long) n, lista.size(), (long long) pc.first,
                    pc.second ? fmt(", the first of %lld", (long long) pc.second).c_str() : "");
        for (size_t i = 0; i < lista.size() && i < 12; ++i) std::printf(" %lld", (long long) lista[i]);
        std::printf("%s\n", lista.size() > 12 ? " …" : "");
    }
    if (!p->nota.empty()) std::printf("   %s%s%s\n", TENUE, p->nota.c_str(), RESET);
    std::printf("   %sThese are estimates (±30 %%), not measurements: they depend on your real GPU, RAM and SSD.%s\n\n", TENUE, RESET);
    return 0;
}

// --equipo ID: el motor ve como mucho la VRAM y la RAM del perfil (en un equipo más pequeño no inventa nada).
static void limitar_equipo(Equipo & e, const PerfilEquipo & p) {
    const uint64_t vram = (uint64_t) (p.vram * 0.95 * 1073741824.0), ram = (uint64_t) (std::max(1.0, p.ram - 3) * 1073741824.0);
    std::vector<Gpu> nuevas;
    bool primera = true;
    for (Gpu g : e.gpus) {
        if (g.integrada) { nuevas.push_back(g); continue; }
        if (!primera) continue;          // el perfil tiene una sola gráfica
        g.libre = std::min(g.libre, vram);
        g.total = std::min(g.total, (uint64_t) (p.vram * 1073741824.0));
        nuevas.push_back(g);
        primera = false;
    }
    e.gpus = nuevas;
    for (auto & x : e.paradas) x.vram = 0;
    e.ram_libre = std::min(e.ram_libre, ram);
    e.ram_total = std::min(e.ram_total, (uint64_t) (p.ram * 1073741824.0));
}

static void anunciar_perfil() {
    if (!g_perfil) return;
    const ModeloPerfil * m = modelo_perfil(g_perfil->modelo);
    std::printf("%s🎯 Profile %s (%s)%s\n", NEGRITA, g_perfil->id.c_str(), g_perfil->nombre.c_str(), RESET);
    if (!m) return;
    Estimacion e;
    const std::string c = cuant_recomendada(*g_perfil, *m, &e);
    imprimir_estimacion(*g_perfil, *m, c.c_str(), e);
}

static int cmd_equipo(const Equipo & e) {
    std::printf("\n%s🖥️  Computer%s\n", NEGRITA, RESET);
    if (e.vistas.empty()) std::printf("  🍳 GPU: none visible\n");
    for (size_t i = 0; i < e.vistas.size(); ++i) {
        const Gpu & g = e.vistas[i];
        const bool usada = std::any_of(e.gpus.begin(), e.gpus.end(), [&](const Gpu & x) { return x.n == g.n; });
        std::string otros;
        for (const auto & b : g.otros_backends) otros += (otros.empty() ? "" : ", ") + b;
        std::printf("  🍳 GPU %zu: %s%s%s · %s\n", i, NEGRITA, g.descripcion.c_str(), RESET, g.familia.c_str());
        std::printf("     %s · %s%s · %s%s",
                    g.integrada ? "shares the RAM" : (gb(g.libre) + " free of " + gb(g.total)).c_str(),
                    g.backend.c_str(), otros.empty() ? "" : (" (also seen by " + otros + ")").c_str(),
                    fmt("memory ≈ %.0f GB/s", g.ancho_banda).c_str(), g.enlace > 0 ? fmt(" · RAM→GPU link %.1f GB/s", g.enlace).c_str() : "");
        std::printf(" · %s%s%s\n", usada ? VERDE : TENUE, usada ? "in use" : "not used", RESET);
        if (g.fabricante == Fabricante::NVIDIA && minus(g.backend) == "vulkan")
            std::printf("     %s💡 It runs on Vulkan; built with CUDA it would be faster (install: cuda).%s\n", TENUE, RESET);
    }
    for (const GpuParada & p : e.paradas) std::printf("  %s🚫 %s: %s%s\n", AMARILLO, p.nombre.c_str(), p.por_que.c_str(), RESET);
    std::printf("  🧑‍🍳 RAM: %s free of %s%s%s\n", gb(e.ram_libre).c_str(), gb(e.ram_total).c_str(),
                e.ram_gbs > 0 ? fmt(" · reads at %.0f GB/s", e.ram_gbs).c_str() : "", e.memoria_unificada ? " · unified memory" : "");
    std::printf("  🏃 CPU: %s · %d cores / %d threads\n", e.cpu.c_str(), e.nucleos, e.hilos);
    {
        const std::vector<Disco> discos = listar_discos();
        const fs::path dir = carpeta_modelos();
        const Disco * d = disco_de(discos, dir);
        std::printf("  🥫 Disk: %s%s free in %s%s\n", d ? (d->id + (d->tipo.empty() ? "" : " (" + d->tipo + ")") + " · ").c_str() : "", gb(disco_libre(dir)).c_str(), ruta_txt(dir).c_str(),
                    discos.size() > 1 ? fmt(" · %zu disks: choose with «cece disk»", discos.size()).c_str() : "");
    }
    std::string bk;
    for (const auto & b : e.backends) bk += (bk.empty() ? "" : ", ") + b;
    std::printf("  ⚙️  Backends loaded: %s · llama.cpp %s\n", bk.c_str(), CECE_LLAMA_TAG);
#if defined(__linux__)
    if (const std::string d = driver_nvidia(); !d.empty())
        std::printf("  🧩 NVIDIA driver: %s%s\n", d == "nvdriver" ? "nvdriver (nvidia_rs, in Rust)" : "NVIDIA's",
                    d == "nvdriver" ? "" : " · to use nvdriver: install it (./instalar.sh nvdriver) and «cece settings backend nvdriver»");
#endif
    const bool hay_gpu_bk = std::any_of(e.backends.begin(), e.backends.end(), [](const std::string & b) { return b != "CPU" && b != "BLAS" && b != "RPC"; });
    if (!hay_gpu_bk)
        std::printf("  %s⚠ This program was built without GPU backends. Install again with Vulkan (for NVIDIA, AMD and Intel) or CUDA.%s\n", AMARILLO, RESET);
    if (g_verbose) std::printf("  %s%s%s\n", TENUE, llama_print_system_info(), RESET);
    std::printf("\n  Choose the graphics card: %scece gpu%s · the disk: %scece disk%s · how it's used: %s--backend vulkan%s (or cuda, nvdriver, rocm, sycl, metal) · measure again: "
                "%scomputer --measure%s\n", CIAN, RESET, CIAN, RESET, CIAN, RESET, CIAN, RESET);
    return 0;
}

// ------------------------------------------------------------------ todos los modelos de una familia (actualizar --todos)
// De los repos GGUF de cuantizadores de confianza, un modelo por nombre base (sin «-GGUF» ni el autor).
static std::string slug_modelo(std::string n) {
    n = minus(n);
    for (const char * suf : {"-gguf", "_gguf", ".gguf", "-guf"}) {
        const size_t k = n.rfind(suf);
        if (k != std::string::npos && k + std::strlen(suf) == n.size()) n.resize(k);
    }
    for (const char * pre : {"qwen_", "deepseek-ai_", "moonshotai_", "openai_"})
        if (empieza(n, pre)) n = n.substr(std::strlen(pre));
    for (char & c : n) if (c == '_' || c == ' ') c = '-';
    return n;
}

static bool repo_de_confianza(const std::string & id) {
    static const char * ok[] = {"unsloth/", "bartowski/", "ggml-org/", "lmstudio-community/", "ista-daslab/", "qwen/", "deepseek-ai/", "moonshotai/"};
    for (const char * c : ok) if (empieza(minus(id), c)) return true;
    return false;
}

// Añade al catálogo lo que falte; devuelve cuántos modelos nuevos.
static int anadir_familia(json & cat, const std::string & familia, const std::vector<RepoEncontrado> & repos) {
    int nuevos = 0;
    for (const auto & r : repos) {
        if (!repo_de_confianza(r.id)) continue;
        const std::string nombre = r.id.substr(r.id.find('/') + 1);
        const std::string id = slug_modelo(nombre);
        if (id.empty() || !contiene(id, minus(familia))) continue;
        if (id.find("-bnb") != std::string::npos || id.find("-mlx") != std::string::npos || id.find("-awq") != std::string::npos) continue;
        bool existe = false;
        for (const auto & m : cat["modelos"])
            if (m.value("id", "") == id || minus(m.value("repo", "")) == minus(r.id)) { existe = true; break; }
        if (existe) continue;
        cat["modelos"].push_back({{"id", id}, {"nombre", nombre}, {"tipo", "(family " + familia + ")"}, {"repo", r.id},
                                  {"alternativas", json::array()}, {"buscar", nombre}, {"nota", "Added by «update --all»."}});
        ++nuevos;
    }
    return nuevos;
}

static int descubrir_familias(json & cat) {
    int total = 0;
    for (const char * fam : {"deepseek", "qwen", "kimi"}) {
        std::string err;
        const auto repos = hf_buscar(fam, err, 200);
        if (repos.empty()) {
            std::printf("  %s·%s %-9s %sHugging Face didn't answer (%s)%s\n", AMARILLO, RESET, fam, TENUE, err.c_str(), RESET);
            continue;
        }
        const int n = anadir_familia(cat, fam, repos);
        std::printf("  %s✓%s %-9s %d new model%s%s\n", VERDE, RESET, fam, n, n == 1 ? "" : "s", n == 1 ? "" : "s");
        total += n;
    }
    return total;
}

// 🔄 actualizar programa: vuelve a lanzar el instalador web, que trae el código nuevo, pone al día las herramientas
// (Git, CMake, Vulkan SDK, Build Tools / paquetes del sistema) y recompila.  En Windows va en otra ventana: este
// programa se cierra para que el instalador pueda reemplazarlo.
// 🔄 From the panel (Settings → Update): the same update, without asking, and the app opens again when it's done.  On
// Windows the update window waits for this program to close (the server shuts down after answering); on Linux and macOS
// it runs in the background and the installer restarts the app.
static bool lanzar_actualizacion(std::string & err) {
    static const char * kRaiz = "https://raw.githubusercontent.com/cece131015-ctrl/cece-local-ai-run/main/";
#if defined(_WIN32)
    const std::string ps = "$env:CECE_REABRIR_APP='1'; Wait-Process -Id " + std::to_string((unsigned long) GetCurrentProcessId()) +
                           " -ErrorAction SilentlyContinue; irm " + std::string(kRaiz) + "instalar-web.ps1 | iex; Read-Host 'Press Enter to close'";
    const std::string orden = "start \"cece-local-ai-run - update\" powershell -NoProfile -ExecutionPolicy Bypass -Command \"" + ps + "\"";
    if (ejecutar_orden(orden) != 0) { err = "couldn't open PowerShell"; return false; }
    return true;
#else
    const fs::path reg = carpeta_datos() / "registros" / "actualizar.log";
    std::error_code ec;
    fs::create_directories(reg.parent_path(), ec);
    const std::string orden = "nohup sh -c 'sleep 2; curl -fsSL " + std::string(kRaiz) + "instalar-web.sh | bash' > '" +
                              ruta_txt(reg) + "' 2>&1 < /dev/null &";
    if (ejecutar_orden(orden) != 0) { err = "couldn't start the update"; return false; }
    return true;
#endif
}

static int actualizar_programa(const Args & a) {
    static const char * kRaiz = "https://raw.githubusercontent.com/cece131015-ctrl/cece-local-ai-run/main/";
    std::printf("\n%s🔄 Update cece-local-ai-run%s (version %s)\n", NEGRITA, RESET, kVersion);
    std::printf("   Brings the new code (engine, app and panel), updates the tools (Git, CMake, Vulkan, compiler) and rebuilds.\n"
                "   It takes a few minutes; your models, chats and settings aren't touched.\n");
    if (!preguntar("Update now?", a)) return 0;
#if defined(_WIN32)
    const std::string ps = "Wait-Process -Id " + std::to_string((unsigned long) GetCurrentProcessId()) +
                           " -ErrorAction SilentlyContinue; irm " + std::string(kRaiz) + "instalar-web.ps1 | iex; Read-Host 'Press Enter to close'";
    const std::string orden = "start \"cece-local-ai-run - update\" powershell -NoProfile -ExecutionPolicy Bypass -Command \"" + ps + "\"";
    if (ejecutar_orden(orden) != 0) {
        std::printf("%s✗ Couldn't open PowerShell.%s Do it by hand: irm %sinstalar-web.ps1 | iex\n", ROJO, RESET, kRaiz);
        return 1;
    }
    std::printf("%s✓ A window opened that updates everything.%s This one closes so the program can be replaced.\n", VERDE, RESET);
    return 0;
#else
    const std::string orden = "curl -fsSL " + std::string(kRaiz) + "instalar-web.sh | bash";
    const int rc = ejecutar_orden(orden);
    if (rc != 0) std::printf("%s✗ The update didn't finish (code %d).%s By hand: %s\n", ROJO, rc, RESET, orden.c_str());
    return rc == 0 ? 0 : 1;
#endif
}

static int cmd_actualizar(const Args & a) {
    if (!a.sueltos.empty()) {
        const std::string q = minus(a.sueltos[0]);
        if (q == "programa" || q == "todo" || q == "cece" || q == "app") return actualizar_programa(a);
        if (q != "catalogo" && q != "catálogo") {
            std::printf("Usage: cece-local-ai-run update [catalogo|program] [--all]\n");
            return 1;
        }
    }
    json cat = cargar_catalogo();
    std::string err;
    // Catálogo remoto opcional (por ejemplo uno tuyo en GitHub): CECE_CATALOGO_URL.
    if (const char * url = std::getenv("CECE_CATALOGO_URL"); url && *url) {
        json remoto;
        if (hf_json(url, remoto, err) && remoto.is_object() && remoto.contains("modelos")) {
            int nuevos = 0;
            for (const auto & r : remoto["modelos"])
                if (r.contains("id") && buscar_entrada(cat, r["id"]) == nullptr) { cat["modelos"].push_back(r); ++nuevos; }
            std::printf("🌐 Remote catalog: %d new models\n", nuevos);
        } else std::printf("%s⚠ Remote catalog: %s%s\n", AMARILLO, err.c_str(), RESET);
    }
    if (a.tiene("--todos")) {
        std::printf("%s🔎 Looking for every DeepSeek, Qwen and Kimi model with GGUF…%s\n", NEGRITA, RESET);
        const int n = descubrir_familias(cat);
        std::printf("   %d new models in the catalog.\n", n);
    }
    for (auto & m : cat["modelos"]) {
        std::string repo = m.value("repo", "");
        std::vector<Cuant> cs;
        if (!repo.empty()) cs = archivos_de_repo(repo, err);
        if (cs.empty() && !m.value("buscar", "").empty())
            for (const auto & f : hf_buscar(m["buscar"], err)) {
                cs = archivos_de_repo(f.id, err);
                if (!cs.empty()) { repo = f.id; break; }
            }
        if (cs.empty()) {
            std::printf("  %s·%s %-22s %sno GGUF yet%s\n", AMARILLO, RESET, m.value("id", "").c_str(), TENUE, RESET);
            continue;
        }
        const bool cambio = repo != m.value("repo", "");
        m["repo"] = repo;
        m["cuantizaciones"] = json::array();
        for (const auto & c : cs) m["cuantizaciones"].push_back({{"nombre", c.nombre}, {"gb", std::round(c.bytes / 1e8) / 10}});
        m["comprobado"] = ahora();
        std::printf("  %s✓%s %-22s %s%s · %zu cuantizaciones (%s – %s)%s%s\n", VERDE, RESET, m.value("id", "").c_str(), TENUE,
                    repo.c_str(), cs.size(), gb(cs.front().bytes).c_str(), gb(cs.back().bytes).c_str(), RESET,
                    cambio ? " · new source" : "");
    }
    cat["actualizado"] = ahora();
    guardar_catalogo(cat);
    std::printf("%s✓ Catalog up to date.%s\n", VERDE, RESET);
    return 0;
}

// 🗜️ comprimir: cuantiza un modelo (de BF16/F16/F32, o de 8 bits) a menos bits con el cuantizador de llama.cpp.
// El original no se toca (salvo con --borrar-original) y el comprimido queda instalado en Modelos/<id>/<CUANT>/.
struct TipoComprimir {
    const char * nombre;
    llama_ftype ftype;
    double bpw;  // bits por peso aproximados del archivo final (para el tamaño y el espacio en disco)
    const char * nota;
};
static const TipoComprimir kTiposComprimir[] = {
    {"Q8_0", LLAMA_FTYPE_MOSTLY_Q8_0, 8.5, "almost the same as the original"},
    {"Q6_K", LLAMA_FTYPE_MOSTLY_Q6_K, 6.56, "very close to the original"},
    {"Q5_K_M", LLAMA_FTYPE_MOSTLY_Q5_K_M, 5.69, "very good quality"},
    {"Q5_K_S", LLAMA_FTYPE_MOSTLY_Q5_K_S, 5.54, ""},
    {"Q4_K_M", LLAMA_FTYPE_MOSTLY_Q4_K_M, 4.89, "the recommended balance"},
    {"Q4_K_S", LLAMA_FTYPE_MOSTLY_Q4_K_S, 4.58, ""},
    {"IQ4_XS", LLAMA_FTYPE_MOSTLY_IQ4_XS, 4.25, "a bit smaller than Q4_K_S"},
    {"IQ4_NL", LLAMA_FTYPE_MOSTLY_IQ4_NL, 4.5, ""},
    {"MXFP4_MOE", LLAMA_FTYPE_MOSTLY_MXFP4_MOE, 4.25, "experts in MXFP4 (MoE models)"},
    {"Q4_0", LLAMA_FTYPE_MOSTLY_Q4_0, 4.5, ""},
    {"Q3_K_L", LLAMA_FTYPE_MOSTLY_Q3_K_L, 4.27, ""},
    {"Q3_K_M", LLAMA_FTYPE_MOSTLY_Q3_K_M, 3.91, "loses some quality"},
    {"Q3_K_S", LLAMA_FTYPE_MOSTLY_Q3_K_S, 3.5, ""},
    {"Q2_K", LLAMA_FTYPE_MOSTLY_Q2_K, 3.35, "loses quite some quality"},
    {"F16", LLAMA_FTYPE_MOSTLY_F16, 16, ""},
    {"BF16", LLAMA_FTYPE_MOSTLY_BF16, 16, ""},
};
static double bits_de_tipo(const std::string & t_in) {
    const std::string t = minus(t_in);
    if (t == "f32") return 32;
    if (t == "f16" || t == "bf16") return 16;
    for (const auto & x : kTiposComprimir) if (minus(x.nombre) == t) return x.bpw;
    if (empieza(t, "q8")) return 8.5;
    if (empieza(t, "q6")) return 6.56;
    if (empieza(t, "q5")) return 5.5;
    if (empieza(t, "q4") || empieza(t, "iq4") || empieza(t, "mxfp4")) return 4.5;
    if (empieza(t, "q3") || empieza(t, "iq3")) return 3.5;
    return 2.5;
}

// llama.cpp escribe el comprimido con std::ofstream, que en Windows lee la ruta en la página de códigos ANSI y no en
// UTF-8: con una «é» en la ruta (en el nombre de usuario, por ejemplo) no abría el archivo.  Se le pasa la ruta en
// ANSI si se puede escribir así; si no, el nombre corto (8.3) del archivo, creado vacío antes.
static std::string ruta_para_llama_escribir(const fs::path & p) {
#if defined(_WIN32)
    if (GetACP() == CP_UTF8) return ruta_txt(p);
    auto a_ansi = [](const std::wstring & w, std::string & s) {
        BOOL perdida = FALSE;
        const int n = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, w.c_str(), -1, nullptr, 0, nullptr, &perdida);
        if (n <= 0 || perdida) return false;
        s.assign((size_t) n, '\0');
        if (WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, w.c_str(), -1, &s[0], n, nullptr, &perdida) <= 0 || perdida) return false;
        s.resize((size_t) n - 1);
        return true;
    };
    std::string s;
    if (a_ansi(p.wstring(), s)) return s;
    { std::ofstream crear(p, std::ios::binary); }
    std::wstring corto(32768, L'\0');
    const DWORD k = GetShortPathNameW(p.wstring().c_str(), &corto[0], (DWORD) corto.size());
    if (k > 0 && k < corto.size()) {
        corto.resize(k);
        if (a_ansi(corto, s)) return s;
    }
#endif
    return ruta_txt(p);
}

// Para enseñar el avance: llama.cpp escribe una línea «[  12/ 733] blk.0.attn_k.weight …» por tensor.
static std::atomic<int> g_comp_hecho{0}, g_comp_total{0};
static int cmd_comprimir(const Args & a) {
    if (a.sueltos.empty()) {
        std::printf("Usage: cece-local-ai-run compress <model|file.gguf> [QUANT] [--threads N] [--borrar-original] [--yes]\n"
                    "     QUANT (default Q4_K_M):");
        for (const auto & x : kTiposComprimir) std::printf(" %s", x.nombre);
        std::printf("\n");
        return 1;
    }
    std::string spec = a.sueltos[0], cuant = a.sueltos.size() > 1 ? a.sueltos[1] : a.str("--cuant", "Q4_K_M");
    if (const size_t dp = spec.rfind(':'); a.sueltos.size() < 2 && dp != std::string::npos && dp > 1 && !fs::exists(ruta(spec))) {
        cuant = spec.substr(dp + 1);  // modelo:CUANT (pero no C:\… en Windows)
        spec = spec.substr(0, dp);
    }
    const TipoComprimir * tipo = nullptr;
    for (const auto & x : kTiposComprimir) if (minus(x.nombre) == minus(cuant)) tipo = &x;
    if (tipo == nullptr) {
        std::printf("%s✗ I can't compress to «%s».%s Choose:", ROJO, cuant.c_str(), RESET);
        for (const auto & x : kTiposComprimir) std::printf(" %s", x.nombre);
        std::printf("\n   (IQ1/IQ2 need an importance matrix: download them ready-made with «install».)\n");
        return 1;
    }
    fs::path origen;
    std::string id;
    bool en_cat = false;
    if (!resolver_modelo(spec, origen, id, en_cat)) {
        std::printf("%s✗ «%s» isn't installed nor an existing .gguf.%s\n", ROJO, spec.c_str(), RESET);
        return 1;
    }
    if (en_cat) {  // del modelo del catálogo se comprime la copia más precisa que haya (la original, si está)
        const fs::path p = gguf_en_carpeta(id, true);
        if (!p.empty() && bits_de_tipo(leer_gguf(p).tipo_principal) > bits_de_tipo(leer_gguf(origen).tipo_principal)) origen = p;
    }
    else if (const fs::path b = carpeta_modelos_de(origen); !b.empty()) {  // un .gguf suelto dentro de Modelos/<carpeta>/…: el comprimido va a la misma carpeta
        std::error_code e;
        const fs::path rel = fs::relative(fs::weakly_canonical(origen, e), fs::weakly_canonical(b, e), e);
        if (!e && !rel.empty() && rel.begin()->string() != ".." && std::distance(rel.begin(), rel.end()) > 1) id = rel.begin()->string();
    }
    const InfoModelo m = leer_gguf(origen);
    if (!m.ok) { std::printf("%s✗ %s%s\n", ROJO, m.error.c_str(), RESET); return 1; }
    const double bits_orig = bits_de_tipo(m.tipo_principal);
    if (bits_orig <= tipo->bpw + 0.05) {
        std::printf("%s✗ The model is already in %s (%.1f bits per weight): compressing it to %s doesn't make it smaller.%s\n", ROJO,
                    m.tipo_principal.c_str(), bits_orig, tipo->nombre, RESET);
        return 1;
    }
    const uint64_t estimado = (uint64_t) ((double) m.bytes_total * tipo->bpw / bits_orig);
    // Nombre: el del original sin «-00001-of-00003» y con la cuantización en lugar de BF16/F16/F32.
    std::string base = ruta_txt(origen.stem());
    {
        static const std::regex trozo("-[0-9]{5}-of-[0-9]{5}$");
        base = std::regex_replace(base, trozo, "");
        static const std::regex prec("([-_.])(BF16|bf16|F16|f16|F32|f32|Q8_0|q8_0)(?=$|[-_.])");
        const std::string nuevo = std::regex_replace(base, prec, std::string("$1") + tipo->nombre);
        base = nuevo == base ? base + "-" + tipo->nombre : nuevo;
    }
    if (id.empty()) id = slug(base, 48);
    const fs::path dir = carpeta_modelos() / id / tipo->nombre;
    const fs::path destino = dir / ruta(base + ".gguf");
    fs::path parcial = destino;
    parcial += ".parte";
    std::error_code ec;
    fs::create_directories(dir, ec);
    const uint64_t libre = disco_libre(dir);
    std::printf("🗜️  %s%s%s · %s → %s%s%s\n", NEGRITA, m.nombre.empty() ? id.c_str() : m.nombre.c_str(), RESET, m.tipo_principal.c_str(),
                CIAN, tipo->nombre, RESET);
    std::printf("   %s now · about %s compressed · %s free on the disk\n", gb(m.bytes_total).c_str(), gb(estimado).c_str(), gb(libre).c_str());
    std::printf("   %sTo: %s%s\n", TENUE, ruta_txt(destino).c_str(), RESET);
    if (libre < estimado + estimado / 50 + (1ULL << 30)) {
        std::printf("%s✗ It doesn't fit: about %s free are needed.%s\n", ROJO, gb(estimado + estimado / 50 + (1ULL << 30)).c_str(), RESET);
        return 1;
    }
    if (fs::exists(destino, ec) && !preguntar("That file already exists. Redo it?", a)) return 0;
    if (!preguntar(fmt("Compress to %s?", tipo->nombre), a)) return 0;

    llama_model_quantize_params qp = llama_model_quantize_default_params();
    qp.ftype = tipo->ftype;
    qp.nthread = (int) a.num("--hilos", 0);
    qp.allow_requantize = bits_orig < 16;  // de 8 bits a menos (se avisa: pierde algo más que desde BF16)
    if (qp.allow_requantize)
        std::printf("%s⚠️  The original is already compressed (%s): from BF16 it would come out a bit better.%s\n", AMARILLO, m.tipo_principal.c_str(), RESET);
    g_comp_hecho = 0;
    g_comp_total = 0;
    llama_log_set([](ggml_log_level nivel, const char * texto, void *) {
        int i = 0, n = 0;
        if (texto && std::sscanf(texto, "[%d/%d]", &i, &n) == 2 && n > 0) {
            const int antes = g_comp_total > 0 ? (int) (100.0 * g_comp_hecho / g_comp_total) : -1;
            g_comp_total = n;
            g_comp_hecho = i;
            if ((int) (100.0 * i / n) != antes || i == n) {
                std::printf("\r   %3d %% · tensor %d of %d   ", (int) (100.0 * i / n), i, n);
                std::fflush(stdout);
            }
        } else if (g_verbose || nivel == GGML_LOG_LEVEL_ERROR) std::fputs(texto, stderr);
    }, nullptr);
    const auto t0 = std::chrono::steady_clock::now();
    const uint32_t rc = llama_model_quantize(ruta_txt(origen).c_str(), ruta_para_llama_escribir(parcial).c_str(), &qp);
    llama_log_set([](ggml_log_level nivel, const char * texto, void *) {
        if (g_verbose || nivel == GGML_LOG_LEVEL_ERROR) std::fputs(texto, stderr);
    }, nullptr);
    std::printf("\n");
    if (rc != 0 || !fs::exists(parcial, ec)) {
        fs::remove(parcial, ec);
        std::printf("%s✗ Couldn't compress (code %u). Try again with --verbose to see why.%s\n", ROJO, rc, RESET);
        return 1;
    }
    fs::remove(destino, ec);
    fs::rename(parcial, destino, ec);
    if (ec) { std::printf("%s✗ Couldn't rename %s: %s%s\n", ROJO, ruta_txt(parcial).c_str(), ec.message().c_str(), RESET); return 1; }
    const double seg = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const InfoModelo nuevo = leer_gguf(destino);
    std::printf("%s✓ Compressed in %.0f min: %s (%s).%s\n", VERDE, seg / 60, ruta_txt(destino.filename()).c_str(), gb(nuevo.bytes_total).c_str(), RESET);

    // Queda instalado (el que se usa al chatear con ese modelo).
    json cat = cargar_catalogo();
    json * ent = buscar_entrada(cat, id);
    if (ent == nullptr) {
        cat["modelos"].push_back({{"id", id}, {"nombre", m.nombre.empty() ? base : m.nombre}, {"tipo", m.es_moe() ? "MoE" : "denso"},
                                  {"repo", ""}, {"buscar", ""}, {"nota", "compressed with cece-local-ai-run"}});
        ent = &cat["modelos"].back();
    }
    (*ent)["instalado"] = {{"cuant", tipo->nombre}, {"archivo", ruta_txt(destino)}, {"bytes", nuevo.bytes_total}, {"fecha", ahora()},
                           {"original", ruta_txt(origen)}};
    if (!m.mtp_aparte.empty()) (*ent)["instalado"]["mtp"] = ruta_txt(m.mtp_aparte);
    guardar_catalogo(cat);

    if (a.tiene("--borrar-original")) {
        // Solo lo que está dentro de la carpeta Modelos (un archivo tuyo de otra carpeta no se borra).
        uint64_t liberado = 0;
        for (const auto & p : m.archivos)
            if (p != destino && !carpeta_modelos_de(p).empty()) {
                liberado += fs::file_size(p, ec);
                fs::remove(p, ec);
            }
        if (liberado) {
            fs::remove(origen.parent_path(), ec);  // su carpeta, si quedó vacía (si no, no se borra)
            std::printf("   🧹 Original deleted: %s free again.\n", gb(liberado).c_str());
            (*ent)["instalado"].erase("original");
            guardar_catalogo(cat);
        }
        else std::printf("   %sThe original is outside the Modelos folder: I don't delete it.%s\n", TENUE, RESET);
    } else std::printf("   %sThe original is still in %s (delete it with --borrar-original if you don't want it).%s\n", TENUE,
                       ruta_txt(origen.parent_path()).c_str(), RESET);
    std::printf("   Try it: %scece-local-ai-run chat %s%s\n", CIAN, id.c_str(), RESET);
    return 0;
}

static int cmd_desinstalar(const Args & a) {
    if (a.sueltos.empty()) { std::printf("Usage: cece-local-ai-run uninstall <model>\n"); return 1; }
    json cat = cargar_catalogo();
    json * m = buscar_entrada(cat, a.sueltos[0]);
    if (m == nullptr || !m->contains("instalado")) { std::printf("%s✗ It isn't installed.%s\n", ROJO, RESET); return 1; }
    // 💽 Su carpeta en cada disco (con --keep al moverlo puede haber dos copias).
    std::vector<fs::path> dirs;
    std::string donde;
    std::error_code ec;
    const fs::path archivo = ruta((*m)["instalado"].value("archivo", ""));
    for (const fs::path & base : carpetas_modelos())
        if (const fs::path dir = base / ruta(m->value("id", "")); fs::exists(dir, ec)) { dirs.push_back(dir); donde += (donde.empty() ? "" : ", ") + ruta_txt(dir); }
    const bool es_nuestro = std::any_of(dirs.begin(), dirs.end(), [&](const fs::path & d) { return esta_dentro(archivo, d); });
    if (const std::string falta = disco_que_falta(m->value("id", "")); !falta.empty()) {
        std::printf("%s✗ %s.%s Connect it to delete the files.\n", ROJO, falta.c_str(), RESET);
        return 1;
    }
    if (!preguntar(fmt("Delete %s%s?", m->value("nombre", "").c_str(), es_nuestro ? (" (" + donde + ")").c_str() : " from the catalog (your file isn't touched)"), a)) return 0;
    if (es_nuestro) for (const auto & dir : dirs) fs::remove_all(dir, ec);
    m->erase("instalado");
    guardar_catalogo(cat);
    std::printf("%s✓ Uninstalled.%s\n", VERDE, RESET);
    return 0;
}

// ------------------------------------------------------------------ 🌐 servir: API local, panel web y agentes
#include "usos.hpp"
#include "servidor.hpp"

static OpcionesServidor opciones_servidor(const Args & a) {
    OpcionesServidor o;
    const json c = cargar_config();
    const json op = c.value("opciones", json::object());
    o.host = a.str("--host", op.value("servir-host", std::string("127.0.0.1")));
    o.puerto = (int) a.num("--puerto", std::atof(op.value("servir-puerto", std::string("8080")).c_str()));
    o.clave = a.str("--clave", entorno("CECE_API_KEY").empty() ? op.value("servir-clave", std::string()) : entorno("CECE_API_KEY"));
    o.modelo = a.sueltos.empty() ? std::string() : a.sueltos[0];
    o.max_locales = std::max(1, (int) a.num("--modelos-a-la-vez", std::atof(op.value("servir-modelos", std::string("1")).c_str())));
    o.ram_ranuras = (size_t) (a.num("--ram-contextos", 0) * 1073741824.0);
    o.paralelo = std::clamp((int) a.num("--paralelo", std::atof(op.value("servir-paralelo", std::string("1")).c_str())), 1, 64);
    o.max_cola = std::max(1, (int) a.num("--cola", std::atof(op.value("servir-cola", std::string("32")).c_str())));
    o.abrir_panel = a.tiene("--abrir") || a.orden == "app";
    o.como_app = a.orden == "app";
    return o;
}

// Is cece serve running there?
static bool servidor_abierto(int puerto) {
    httplib::Client c("127.0.0.1", puerto);
    c.set_connection_timeout(2, 0);
    const auto r = c.Get("/health");
    return r && r->status == 200;
}

// 🎤 cece voice [install|say TEXT|listen FILE]: the voice that listens and speaks in this computer.
static int cmd_voz(const Args & a) {
    std::vector<std::string> s = a.sueltos;
    const std::string q = s.empty() ? "" : minus(s[0]);
    if (!s.empty()) s.erase(s.begin());
    std::string err;
    if (q == "install" || q == "instalar") {
        if (voz::mb_que_faltan() < 1) { std::printf("%s✓ The voice is already installed.%s\n", VERDE, RESET); return 0; }
        if (!voz::instalar(err)) { std::printf("%s✗ %s%s\n", ROJO, err.c_str(), RESET); return 1; }
        std::printf("%s✓ Voice installed.%s Press 🎤 in the panel to give orders, or «Live» to talk.\n", VERDE, RESET);
        return 0;
    }
    if (q == "remove" || q == "quitar") {
        std::error_code ec;
        for (const auto * p : {voz::kOir, voz::kDecir}) for (int i = 0; i < 2; ++i) fs::remove(voz::carpeta() / p[i].archivo, ec);
        std::printf("%s✓ Voice removed.%s\n", VERDE, RESET);
        return 0;
    }
    if (q == "say" || q == "decir" || q == "listen" || q == "escuchar") {
        ggml_backend_load_all();
        llama_backend_init();
    }
    if (q == "say" || q == "decir") {
        std::string t;
        for (const auto & x : s) t += (t.empty() ? "" : " ") + x;
        if (a.tiene("--sonidos")) {  // (lo que va a leer y con qué sonidos: sin abrir la voz)
            const std::string p = voz::para_decir(t);
            std::printf("%s\n%s\n%s\n", voz::idioma_de(p).c_str(), voz::con_palabras(p).c_str(), voz::fonemas_es(p).c_str());
            return 0;
        }
        if (recortar(t).empty()) { std::printf("Usage: cece voice say \"Hola, soy Cece\" [--voice woman|man] [--file voice.wav]\n"); return 1; }
        voz::Habla h;
        const std::string v = minus(a.str("--voice"));
        const voz::Dicho d = h.decir(t, "es", v == "man" || v == "hombre" ? "hombre" : v == "woman" || v == "mujer" ? "" : v);
        if (!d.error.empty() || d.wav.empty()) { std::printf("%s✗ %s%s\n", ROJO, d.error.empty() ? "there's nothing to say" : d.error.c_str(), RESET); return 1; }
        const std::string pedido = a.str("--file", a.str("--archivo"));
        const fs::path f = pedido.empty() ? fs::temp_directory_path() / "cece-voz.wav" : ruta(pedido);
        if (!escribir_archivo(f, d.wav)) { std::printf("%s✗ Couldn't write %s%s\n", ROJO, ruta_txt(f).c_str(), RESET); return 1; }
        std::printf("%s🔊 %.1f s of voice in %.1f s · %s%s%s\n", TENUE, d.dura, d.tardo, d.voz.c_str(), pedido.empty() ? "" : (" · " + ruta_txt(f)).c_str(), RESET);
        if (!pedido.empty()) return 0;
        std::string salida;
#if defined(_WIN32)
        poner_entorno("CECE_WAV", ruta_txt(f));
        const std::vector<std::string> toca = {"powershell", "-NoProfile", "-Command", "(New-Object Media.SoundPlayer $env:CECE_WAV).PlaySync()"};
#elif defined(__APPLE__)
        const std::vector<std::string> toca = {"afplay", ruta_txt(f)};
#else
        const std::vector<std::string> toca = {"aplay", "-q", ruta_txt(f)};
#endif
        const int rc = correr_con_tiempo(toca, fs::temp_directory_path(), 120, salida, 4000);
        std::error_code ec;
        if (rc != 0) std::printf("%s⚠ I couldn't play it: use --file to save it.%s\n", AMARILLO, RESET);
        fs::remove(f, ec);
        return rc == 0 ? 0 : 1;
    }
    if (q == "listen" || q == "escuchar") {
        if (s.empty()) { std::printf("Usage: cece voice listen FILE   (WAV, MP3, FLAC; with ffmpeg, any audio or video)\n"); return 1; }
        std::string datos, salida;
        fs::path f = ruta(s[0]), wav;
        std::error_code ec;
        if (!fs::exists(f, ec)) { std::printf("%s✗ It doesn't exist: %s%s\n", ROJO, s[0].c_str(), RESET); return 1; }
        const std::string e = minus(ruta_txt(f.extension()));
        if (e != ".wav" && e != ".mp3" && e != ".flac") {
            wav = fs::temp_directory_path() / "cece-oir.wav";
            if (correr_con_tiempo({"ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-i", ruta_txt(f), "-vn", "-ac", "1", "-ar", "16000", ruta_txt(wav)}, fs::temp_directory_path(), 900, salida, 4000) != 0) {
                std::printf("%s✗ To listen to %s files, ffmpeg is needed.%s\n", ROJO, e.c_str(), RESET);
                return 1;
            }
            f = wav;
        }
        leer_archivo(f, datos);
        if (!wav.empty()) fs::remove(wav, ec);
        voz::Escucha x;
        const voz::Oido o = x.oir(datos, "Cece", [] { return !g_parar.load(); });
        if (!o.error.empty()) { std::printf("%s✗ %s%s\n", ROJO, o.error.c_str(), RESET); return 1; }
        std::printf("%s\n%s🎤 %.1f s of sound in %.1f s%s%s\n", o.texto.empty() ? "(nobody speaks)" : o.texto.c_str(), TENUE, o.dura, o.tardo, o.idioma.empty() ? "" : (" · " + o.idioma).c_str(), RESET);
        return 0;
    }
    std::printf("\n%s🎤 Voice%s  it listens and speaks in this computer, without Internet\n", NEGRITA, RESET);
    std::printf("  Listens: Qwen3-ASR 0.6B  %s\n  Speaks:  Kokoro 82M      %s\n\n", voz::instalada(voz::kOir) ? "✓" : "not installed", voz::instalada(voz::kDecir) ? "✓" : "not installed");
    if (voz::mb_que_faltan() > 1) std::printf("  %scece voice install%s            download it (%.1f GB, once)\n", CIAN, RESET, voz::mb_que_faltan() / 1000);
    std::printf("  %scece voice say \"Hola\"%s         say something   ·   %scece voice listen FILE%s   write what a recording says\n", CIAN, RESET, CIAN, RESET);
    std::printf("  In the panel: 🎤 to give orders without the keyboard, and «Live» to talk with the AI.\n");
    return 0;
}

// 🌍 cece tunnel [internet|home]: Cece from outside, or from the other devices at home.  Open until Ctrl+C.
static int cmd_tunel(const Args & a) {
    const std::string q = a.sueltos.empty() ? "" : minus(a.sueltos[0]);
    const auto mal = [](const std::string & s) { std::printf("%s✗ %s%s\n", ROJO, s.c_str(), RESET); return 1; };
    const bool casa = q == "home" || q == "lan" || q == "casa", internet = q == "internet" || q == "ssh";
    if (!casa && !internet) {
        std::printf("\n%s🌍 Tunnels%s: use Cece from other devices, always with a key (also in the panel: 🌍 Tunnels)\n\n", NEGRITA, RESET);
        std::printf("  %scece tunnel home%s                       for the devices of your network\n", CIAN, RESET);
        std::printf("  %scece tunnel internet%s                   from anywhere, by SSH, with a free service:\n", CIAN, RESET);
        for (const auto & s : tunel::servicios()) std::printf("      --service %-14s %s%s%s\n", s.id, TENUE, s.nota, RESET);
        std::printf("  %scece tunnel internet --server USER@HOST%s by SSH with a server of yours: nobody in between\n", CIAN, RESET);
        std::printf("  --minutes N   it closes by itself (480; 0: when you close it)   --port N   (8095)\n"
                    "  --control     from the Internet, also the console, the apps and the agents that control this PC\n");
        return q.empty() ? 0 : 1;
    }
    const OpcionesServidor o = opciones_servidor(Args{});
    if (!servidor_abierto(o.puerto)) return mal("cece isn't open: start it in another window with «cece serve» (or open the app) and try again");
    tunel::Pedido p;
    p.internet = internet;
    p.destino = a.str("--server");
    p.servicio = p.destino.empty() ? minus(a.str("--service", "localhost.run")) : "propio";
    p.puerto = (int) a.num("--puerto", 8095);
    p.minutos = std::max(0, (int) a.num("--minutes", 480));
    p.control = a.tiene("--control");
    p.puerto_panel = o.puerto;
    p.puerto_movil = (int) a.num("--movil-puerto", 8090);
    {
        httplib::Client c("127.0.0.1", p.puerto_movil);
        c.set_connection_timeout(2, 0);
        if (!c.Get("/movil/icono.svg")) p.puerto_movil = 0;
    }
    p.clave_api = o.clave;
    if (p.puerto < 1 || p.puerto > 65535) return mal("that port isn't valid");
    if (internet && p.servicio != "propio")
        std::printf("%s⚠ The traffic goes through the servers of %s, which could read it.%s With a server of yours (--server) it couldn't be read by anyone.\n", AMARILLO, p.servicio.c_str(), RESET);
    if (internet && p.control) std::printf("%s⚠ --control: whoever has the key and a paired phone can run commands on this PC from the Internet.%s\n", AMARILLO, RESET);
    if (internet && !preguntar("Open Cece to the Internet?", a)) return 1;
    instalar_ctrl_c();
    g_generando = true;
    tunel::Tunel t;
    std::string err, dicho, url;
    if (!t.abrir(p, err)) return mal(err);
    std::printf("%s🌍 Opening the tunnel…%s\n", TENUE, RESET);
    while (!hay_que_parar()) {
        const json j = t.estado();
        if (!j.value("abierto", false)) return mal(j.value("error", "").empty() ? "closed" : j.value("error", ""));
        if (const std::string e = j.value("error", ""); !e.empty() && e != dicho) { dicho = e; std::printf("%s   ⚠ %s: trying again…%s\n", AMARILLO, e.c_str(), RESET); }
        if (const std::string u = j.value("url", ""); !u.empty() && u != url) {
            url = u;
            if (j.contains("como")) std::printf("\n   On the other device, first:  %s%s%s\n", CIAN, j.value("como", "").c_str(), RESET);
            std::printf("\n%s✓ Open:%s %s%s%s\n   Key: %s%s%s\n", VERDE, RESET, CIAN, u.c_str(), RESET, NEGRITA, j.value("clave", "").c_str(), RESET);
            if (j.value("pagina", false) && !j.contains("como")) std::printf("%s\n", movil::qr_terminal(j.value("enlace", "")).c_str());
            std::printf("   %sAPI: %s/v1 (with a key of «cece api-keys create NAME») · Ctrl+C closes it%s\n", TENUE, u.c_str(), RESET);
        }
        std::fflush(stdout);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
    std::printf("\n%s✓ Closed.%s\n", VERDE, RESET);
    return 0;
}

static int cmd_servir(const Args & a, const Equipo & e) {
    g_modo_servidor = true;
    instalar_ctrl_c();
    Servidor s(a, e, opciones_servidor(a));
    return s.correr();
}

// 🔑 cece api-keys [list | create NAME | revoke ID]: keys for cece's own API (other programs, your network, your phone).
static int cmd_claves_api(const Args & a) {
    ClavesApi & c = ClavesApi::una();
    const std::string q = a.sueltos.empty() ? "list" : minus(a.sueltos[0]);
    if (q == "create" || q == "new" || q == "crear" || q == "nueva") {
        std::string nombre;
        for (size_t i = 1; i < a.sueltos.size(); ++i) nombre += (nombre.empty() ? "" : " ") + a.sueltos[i];
        const auto n = c.crear(nombre);
        std::printf("%s✓ New API key «%s» (id %s).%s Copy it now, it won't be shown again:\n\n   %s%s%s\n\n", VERDE, n.nombre.c_str(), n.id.c_str(),
                    RESET, NEGRITA, n.clave.c_str(), RESET);
        std::printf("%sUse it as «Authorization: Bearer KEY» (OpenAI) or «x-api-key: KEY» (Anthropic).  To reach cece from other devices,\n"
                    "start it with --host 0.0.0.0 (cece-local-ai-run settings servir-host 0.0.0.0).%s\n", TENUE, RESET);
        return 0;
    }
    if (q == "revoke" || q == "delete" || q == "remove" || q == "borrar" || q == "quitar" || q == "revocar") {
        if (a.sueltos.size() < 2) { std::printf("%s✗ Which one? cece-local-ai-run api-keys revoke ID%s\n", ROJO, RESET); return 1; }
        if (!c.borrar(a.sueltos[1])) { std::printf("%s✗ There's no key with id «%s».%s\n", ROJO, a.sueltos[1].c_str(), RESET); return 1; }
        std::printf("%s✓ Key %s revoked: programs using it can no longer reach the API.%s\n", VERDE, a.sueltos[1].c_str(), RESET);
        return 0;
    }
    const auto l = c.listar();
    if (l.empty()) {
        std::printf("%s🔑 No API keys: only this computer can use cece's API.%s Create one: %scece-local-ai-run api-keys create NAME%s\n", TENUE, RESET, CIAN, RESET);
        return 0;
    }
    std::printf("\n%s🔑 API keys%s\n\n", NEGRITA, RESET);
    for (const auto & k : l)
        std::printf("  %s%-12s%s %-24s %s%s…%s  created %s · last used %s\n", CIAN, k.value("id", "").c_str(), RESET, k.value("nombre", "").c_str(),
                    TENUE, k.value("prefijo", "").c_str(), RESET, k.value("creada", "").c_str(),
                    k.value("usada", "").empty() ? "never" : k.value("usada", "").c_str());
    std::printf("\n  %scece-local-ai-run api-keys revoke ID%s removes one.\n", TENUE, RESET);
    return 0;
}

// 🔌 Connect a tool installed on this computer (as an extra option: its default doesn't change).  true: connected.
static bool conectar_integracion(const Integracion & x, const std::string & clave, std::string & msg) {
    const bool ok = escribir_integracion(x, msg);
    if (ok && x.id == "codex") lanzador_codex(carpeta_del_programa(), clave);
    return ok;
}

static int cmd_integrar(const Args & a) {
    const OpcionesServidor o = opciones_servidor(Args{});
    const std::string base = "http://" + (o.host == "0.0.0.0" ? std::string("127.0.0.1") : o.host) + ":" + std::to_string(o.puerto);
    std::string modelo = a.str("--modelo");
    if (modelo.empty()) {
        fs::path f;
        std::string id;
        bool en = false;
        if (resolver_modelo("", f, id, en)) modelo = id;
    }
    const auto v = integraciones(base, o.clave, modelo, carpeta_del_programa());
    const std::string q = a.sueltos.empty() ? "" : minus(a.sueltos[0]);
    // --auto (the installer, when installing and updating): every installed tool that isn't connected yet.
    if (a.tiene("--auto") || q == "auto") {
        int n = 0;
        for (const auto & x : v) {
            if (!x.instalado || x.archivo.empty()) continue;
            if (x.conectado && !a.tiene("--rehacer")) { std::printf("%s✓ %s: already connected%s\n", TENUE, x.nombre.c_str(), RESET); continue; }
            std::string msg;
            const bool ok = conectar_integracion(x, o.clave, msg);
            std::printf("%s%s %s: %s%s\n", ok ? VERDE : AMARILLO, ok ? "✓" : "⚠", x.nombre.c_str(), msg.c_str(), RESET);
            n += ok;
        }
        if (n == 0) std::printf("%s🔌 No new coding tools to connect (Claude Code, Codex, OpenCode, Continue, Aider).%s\n", TENUE, RESET);
        return 0;
    }
    if (q.empty()) {
        std::printf("\n%s🔌 Connect your tools to cece serve%s %s(%s) · cece is added as an extra option%s\n\n", NEGRITA, RESET, TENUE, base.c_str(), RESET);
        for (const auto & x : v)
            std::printf("  %s%-12s%s %s%s\n", CIAN, x.id.c_str(), RESET, x.nombre.c_str(),
                        x.formato == "env" ? "" : x.conectado ? "  ✓ connected" : x.instalado ? "  · installed" : "");
        std::printf("\n  %scece-local-ai-run integrate <name>%s shows what to add · %s--write%s writes it · %s--auto%s connects every installed one.\n",
                    CIAN, RESET, CIAN, RESET, CIAN, RESET);
        return 0;
    }
    for (const auto & x : v) {
        if (x.id != q && !(q == "claude" && x.id == "claude-code") && !(q == "continue" && x.id == "vscode")) continue;
        std::printf("\n%s%s%s%s\n", NEGRITA, x.nombre.c_str(), RESET, x.archivo.empty() ? "" : ("  →  " + x.archivo).c_str());
        std::printf("\n%s\n%s%s%s\n", x.texto.c_str(), TENUE, x.nota.c_str(), RESET);
        if (a.tiene("--escribir")) {
            if (!preguntar(fmt("Write it to %s?", x.archivo.c_str()), a)) return 1;
            std::string msg;
            const bool ok = conectar_integracion(x, o.clave, msg);
            std::printf("%s%s %s%s\n", ok ? VERDE : AMARILLO, ok ? "✓" : "⚠", msg.c_str(), RESET);
            return ok ? 0 : 1;
        }
        std::printf("\n%sStart the server first: cece-local-ai-run serve%s\n", TENUE, RESET);
        return 0;
    }
    std::printf("%s✗ I don't know «%s».%s There are: claude-code, codex, opencode, vscode, aider, openai\n", ROJO, q.c_str(), RESET);
    return 1;
}

// 📖 cece engram [estado | aprender RUTA… | buscar TEXTO | borrar]: el diccionario Engram de texto (para todos los modelos).
static int cmd_engram(const Args & a) {
    Engram & en = Engram::global();
    const std::string que = a.sueltos.empty() ? "estado" : minus(a.sueltos[0]);
    if (!en.activo() && que != "borrar") {
        std::printf("%s📖 The Engram dictionary is off (cece settings engram si to turn it on).%s\n", AMARILLO, RESET);
        return que == "estado" ? 0 : 1;
    }
    if (que == "aprender" || que == "anadir" || que == "añadir" || que == "leer") {
        if (a.sueltos.size() < 2) { std::printf("Usage: cece engram learn <file or folder>…\n"); return 1; }
        size_t archivos = 0, nuevos = 0;
        for (size_t i = 1; i < a.sueltos.size(); ++i) {
            const fs::path p = ruta(a.sueltos[i]);
            std::error_code ec;
            if (fs::is_directory(p, ec)) {
                for (auto it = fs::recursive_directory_iterator(p, fs::directory_options::skip_permission_denied, ec);
                     !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                    const std::string n = ruta_txt(it->path().filename());
                    if (it->is_directory(ec)) {
                        if (n == ".git" || n == "node_modules" || n == "build" || n == "target" || n == ".venv" || n == "__pycache__")
                            it.disable_recursion_pending();
                        continue;
                    }
                    if (!it->is_regular_file(ec)) continue;
                    ++archivos;
                    if (en.aprender_archivo(it->path())) ++nuevos;
                    if (archivos >= 20000) break;
                }
            } else if (fs::is_regular_file(p, ec)) {
                ++archivos;
                if (en.aprender_archivo(p)) ++nuevos;
            } else {
                std::printf("%s⚠ It doesn't exist: %s%s\n", AMARILLO, a.sueltos[i].c_str(), RESET);
            }
        }
        std::printf("%s✓ 📖 %zu new file%s%s in the dictionary%s (%zu looked at; binaries and those already learned are skipped).\n", VERDE,
                    nuevos, nuevos == 1 ? "" : "s", "", RESET, archivos);
        return 0;
    }
    if (que == "buscar" || que == "continuar") {
        std::string t;
        for (size_t i = 1; i < a.sueltos.size(); ++i) t += (i > 1 ? " " : "") + a.sueltos[i];
        if (t.empty()) { std::printf("Usage: cece engram search \"text\"\n"); return 1; }
        const std::string c = en.continuar(t, 200);
        if (c.empty()) { std::printf("%s(nothing: the dictionary doesn't know what comes next)%s\n", TENUE, RESET); return 1; }
        std::printf("%s%s%s%s%s%s\n", TENUE, t.c_str(), RESET, VERDE, c.c_str(), RESET);
        return 0;
    }
    if (que == "borrar" || que == "vaciar") {
        en.borrar();
        std::printf("%s✓ Engram dictionary cleared.%s\n", VERDE, RESET);
        return 0;
    }
    const Engram::Estado e = en.estado();
    std::printf("\n%s📖 Engram dictionary%s %s(%s)%s\n", NEGRITA, RESET, TENUE, e.carpeta.c_str(), RESET);
    std::printf("   %s of %s · %llu texts learned · %llu keys\n", gb(e.bytes).c_str(), gb(e.tope).c_str(),
                (unsigned long long) e.entradas, (unsigned long long) e.claves);
    std::printf("   It learns from your chats, from the code and documents the agent reads or writes and from those you give it (RAG),\n"
                "   and suggests that text to any model while it writes: the model checks it (what it writes doesn't change).\n");
    std::printf("\n   %scece engram learn <folder>%s    teach it your code or your documents\n", CIAN, RESET);
    std::printf("   %scece engram search \"text\"%s     what it would suggest after that text\n", CIAN, RESET);
    std::printf("   %scece engram clear%s                empty it  ·  %scece settings engram no%s  turn it off\n", CIAN, RESET, CIAN, RESET);
    return 0;
}

int main(int argc, char ** argv) {
    Args a = leer_args(argumentos(argc, argv));
    if (a.tiene("--datos-de")) poner_entorno("CECE_HOME", a.str("--datos-de"));  // (Cece reabierto como administrador)
    preparar_consola(a.tiene("--sin-color"));
    g_verbose = a.tiene("--verbose") || std::getenv("CECE_VERBOSE") != nullptr;
    organizar_carpetas();  // Modelos/ y UserAndChats/ (y mueve lo que dejó una versión anterior)
    // ⚙️ Los ajustes guardados con «config» (lo escrito en la orden manda).
    g_args_escritos = a;
    const bool con_disco = a.tiene("--disco");
    if (a.orden != "config" && a.orden != "configurar" && a.orden != "ajustes" && a.orden != "completar") {
        aplicar_config(a);
        preparar_consola(a.tiene("--sin-color"));
    }
    g_barra = a.tiene("--progreso");
    // 💽 El disco de los modelos: el de la orden, el de CECE_MODELOS o el elegido con «cece disk».
    if (con_disco) a.v["--dicho-disco"] = "1";
    else if (!entorno("CECE_MODELOS").empty()) a.v.erase("--disco");
    {
        std::string err;
        Args b = a;
        if (!con_disco && !b.tiene("--disco") && entorno("CECE_MODELOS").empty()) b.v["--disco"] = cargar_config().value("opciones", json::object()).value("disco", std::string());
        if (!aplicar_disco(b, con_disco, err) && con_disco) { std::printf("%s✗ --disk: %s.%s See them with: %scece disk%s\n", ROJO, err.c_str(), RESET, CIAN, RESET); return 1; }
    }
    if (a.tiene("--permissions")) {
        const std::string v = minus(a.str("--permissions"));
        if (v != "ask" && v != "free" && v != "admin") { std::printf("%s✗ --permissions has to be ask, free or admin%s\n", ROJO, RESET); return 1; }
        // (lo guardado se lee al empezar cada tarea; aquí, solo lo que diga la orden)
        for (const auto & x : argumentos(argc, argv)) if (empieza(x, "--permi")) g_permisos_orden = (int) permisos_de(v);
    }
    Engram::global().activar(!a.tiene("--sin-engram") && minus(a.str("--engram", "si")) != "no");  // 📖
    llama_log_set([](ggml_log_level nivel, const char * texto, void *) {
        if (!g_verbose && std::strstr(texto, "failed to initialize CUDA") != nullptr) return;  // (la NVIDIA no va: lo explican avisar_gpus y «cece gpu»)
        if (nivel == GGML_LOG_LEVEL_ERROR && g_silenciar_llama.load()) anotar_error_llama(texto);
        if (g_verbose || (nivel == GGML_LOG_LEVEL_ERROR && !g_silenciar_llama.load())) std::fputs(texto, stderr);
    }, nullptr);
    mtmd_helper_log_set([](ggml_log_level nivel, const char * texto, void *) {  // (la visión: lo mismo)
        if (g_verbose || (nivel == GGML_LOG_LEVEL_ERROR && !g_silenciar_llama.load())) std::fputs(texto, stderr);
    }, nullptr);
    if (a.tiene("--version")) { std::printf("cece-local-ai-run %s (llama.cpp %s)\n", kVersion, CECE_LLAMA_TAG); return 0; }
    if (a.orden.empty() || a.orden == "ayuda" || a.tiene("--ayuda") || a.tiene("-h") || a.tiene("--help")) {
        ayuda();
        return 0;
    }
    {
        static const char * kOrdenes[] = {"chat", "chats", "bench", "analizar", "instalar", "install", "buscar", "modelos", "equipo",
                                          "graficas", "gráficas", "controladores", "actualizar", "update", "usar", "desinstalar",
                                          "perfil", "perfiles", "plugins", "plugin", "config", "configurar", "ajustes",
                                          "completar", "comprimir", "cuantizar", "claves", "api", "apikeys", "voz", "__probar-ik", "__cpu-ik", "__ik", "__al-dia", "servir", "serve",
                                          "servidor", "integrar", "integraciones", "claves-api", "tunel", "mcp", "agente", "agent", "__probar-vision", "__probar-internet", "__probar-vivo", "__probar-equipo", "__probar-cuant", "__probar-navegador", "__probar-ocr", "__probar-bucles", "__probar-bajar", "__probar-generar", "__probar-comprimir", "__probar-permisos", "app", "engram", "diccionario", "optimizar", "dflash", "gpu", "disco", "cuestionario"};
        bool conocida = false;
        for (const char * o : kOrdenes) conocida |= a.orden == o;
        if (!conocida) {
            std::printf("%s✗ I don't know the command «%s».%s See them with: %scece-local-ai-run help%s\n", ROJO, a.orden.c_str(), RESET,
                        CIAN, RESET);
            return 1;
        }
    }
    if (a.orden == "mcp") {  // (antes de escribir nada: por la salida solo va el protocolo)
        instalar_plugins_de_serie();
        return servir_mcp(kVersion);
    }
    instalar_plugins_de_serie();  // los plugins que trae el programa (solo escribe lo que falte o haya cambiado)
    // 🤖 «agente» es el chat en modo agente (controla el equipo).
    if (a.orden == "agente" || a.orden == "agent") {
        a.orden = "chat";
        a.v["--modo"] = "agente";
    }
    // 🛡️ El agente como administrador: se pide ahora, antes de cargar nada.
    if (a.orden == "chat" && (minus(a.str("--modo")) == "agente" || minus(a.str("--modo")) == "agent") && permisos_agente() == Permisos::Admin) {
        const int r = pedir_administrador(argumentos(argc, argv));
        if (r == 1) { std::printf("%s✓ Cece goes on in the administrator window.%s\n", VERDE, RESET); return 0; }
        if (r == 2) {
            std::printf("%s✗ The administrator permission wasn't given.%s Try again, or without administrator: %scece agent --permissions free%s\n",
                        ROJO, RESET, CIAN, RESET);
            return 1;
        }
    }

    if (a.orden == "config" || a.orden == "configurar" || a.orden == "ajustes") return cmd_config(a);
    if (a.orden == "completar") return cmd_completar(a);
    if ((a.orden == "actualizar" || a.orden == "update") && !a.sueltos.empty()) {
        const std::string q = minus(a.sueltos[0]);
        if (q == "programa" || q == "todo" || q == "cece" || q == "app") return actualizar_programa(a);
    }
    if (a.orden == "perfil" || a.orden == "perfiles") return cmd_perfil(a);
    if (a.orden == "claves" || a.orden == "api" || a.orden == "apikeys") return cmd_claves(a);
    if (a.orden == "voz") return cmd_voz(a);
    std::vector<std::string> usos;
    if (a.orden == "cuestionario" && !preguntar_usos(a, usos)) return a.sueltos.empty() ? 0 : 1;  // 🎯 (lo demás, con el equipo ya mirado)
    if (a.orden == "__cpu-ik") {  // (el instalador rápido: qué copia de ik_llama.cpp con CUDA va mejor en esta CPU)
        const char * const de512[] = {"AVX512F", "AVX512BW", "AVX512DQ", "AVX512VL", "AVX512VNNI", "AVX512VBMI"};
        const bool si512 = std::all_of(std::begin(de512), std::end(de512), [](const char * m) { return cpu_tiene(m); });
        std::printf("%s\n", si512 ? "avx512" : cpu_tiene("AVX2") && cpu_tiene("FMA") && cpu_tiene("F16C") ? "avx2" : "no");
        return 0;
    }
    if (a.orden == "__al-dia") return al_dia::mirar(minus(a.str("--actualizar", "auto")), kVersion, a.tiene("--ya"));  // 🔄 (lo lanza un Cece abierto)
    if (a.orden == "__ik") {  // (el instalador rápido: qué versión de ik_llama.cpp espera el programa)
        std::printf("%s\n", kIkVersion);
        return 0;
    }
    if (a.orden == "__probar-ik") return probar_ik_aqui(a.sueltos.empty() ? std::string() : a.sueltos[0], a.tiene("--reordenar"), a.tiene("--kv8"));
    if (a.orden == "__probar-equipo") return probar_equipo_aqui(a);
    if (a.orden == "__probar-navegador") return probar_navegador_aqui(a);
    if (a.orden == "__probar-internet") return probar_internet_aqui(a);
    if (a.orden == "__probar-vivo") return probar_vivo_aqui();
    if (a.orden == "__probar-ocr") return probar_ocr_aqui(a);
    if (a.orden == "__probar-permisos") return probar_permisos_aqui();
    if (a.orden == "__probar-bucles") return probar_bucles_aqui();
    if (a.orden == "__probar-bajar") {  // __probar-bajar URL DESTINO ESPERADO
        if (a.sueltos.size() < 3) { std::printf("Uso: __probar-bajar URL DESTINO ESPERADO\n"); return 1; }
        std::string err;
        const bool ok = descargar_de(args_curl(), a.sueltos[0], ruta(a.sueltos[1]), (uint64_t) std::atoll(a.sueltos[2].c_str()), err);
        std::printf("%s\n", ok ? "BAJAR BIEN" : ("BAJAR MAL: " + err).c_str());
        return ok ? 0 : 1;
    }
    if (a.orden == "__probar-generar") return probar_generar_aqui(a.tiene("--conservar"));
    if (a.orden == "__probar-comprimir") return probar_comprimir_aqui(a);
    if (a.orden == "__probar-cuant") {
        // (para las pruebas) Cómo se agrupan los archivos de un repo en cuantizaciones: «ruta:bytes» … → una línea por
        // cuantización, y qué proyector de imágenes se bajaría con la primera.
        std::vector<ArchivoRepo> v;
        for (const auto & x : a.sueltos) {
            const size_t i = x.rfind(':');
            v.push_back({x.substr(0, i), i == std::string::npos ? 0 : (uint64_t) std::strtoull(x.c_str() + i + 1, nullptr, 10)});
        }
        const auto cs = agrupar_cuant(v);
        for (const auto & c : cs) std::printf("cuant %s %.1f GB %zu archivo(s) primero=%s\n", c.nombre.c_str(), c.bytes / 1e9, c.archivos.size(), c.archivos[0].c_str());
        if (!cs.empty()) std::printf("mmproj=%s\n", elegir_mmproj(v, cs[0].archivos[0]).c_str());
        return 0;
    }
    if (a.orden == "integrar" || a.orden == "integraciones") return cmd_integrar(a);
    if (a.orden == "claves-api") return cmd_claves_api(a);
    if (a.orden == "tunel") return cmd_tunel(a);
    if (a.orden == "disco") return cmd_disco(a);
    if (a.orden == "chat") {   // ☁️ por API: sin cargar gráficas ni llama.cpp
        const int rc = chat_remoto(a);
        if (rc >= 0) return rc;
    }
    if (a.orden == "plugins" || a.orden == "plugin") return cmd_plugins(a);
    if (a.tiene("--equipo")) {
        g_perfil = buscar_perfil(a.str("--equipo"));
        if (!g_perfil) {
            std::printf("%s✗ I don't know the profile «%s».%s See them with: cece-local-ai-run profile\n", ROJO, a.str("--equipo").c_str(), RESET);
            return 1;
        }
        // Sin modelo ni cuantización pedidos, los del perfil.
        const bool usa_modelo = a.orden == "chat" || a.orden == "bench" || a.orden == "analizar" || a.orden == "instalar" || a.orden == "install";
        if (usa_modelo && a.sueltos.empty() && !a.tiene("--continuar")) a.sueltos.push_back(g_perfil->modelo);
        if (usa_modelo && !a.tiene("--cuant"))
            if (const ModeloPerfil * m = modelo_perfil(g_perfil->modelo)) a.v["--cuant"] = cuant_recomendada(*g_perfil, *m);
        if (!a.tiene("--contexto")) a.v["--contexto"] = std::to_string(g_perfil->contexto);
    }

    ggml_backend_load_all();
    llama_backend_init();
    if (a.orden == "comprimir" || a.orden == "cuantizar") {
        const int rc = cmd_comprimir(a);
        llama_backend_free();
        return rc;
    }
    // 🪟 cece app: en Windows abre la app (cece-app.exe, una ventana con el panel); en Linux y macOS, el panel en una
    // ventana propia del navegador (Chrome, Chromium o Edge en modo app) con el servidor detrás.
    if (a.orden == "app") {
#if defined(_WIN32)
        const fs::path app = carpeta_del_programa() / "cece-app.exe";
        std::error_code ec;
        if (fs::exists(app, ec)) {
            std::wstring args;
            if (a.tiene("--puerto")) args = L"--puerto " + ruta(a.str("--puerto")).wstring();
            const auto r = (intptr_t) ShellExecuteW(nullptr, L"open", app.wstring().c_str(), args.empty() ? nullptr : args.c_str(), nullptr, SW_SHOWNORMAL);
            if (r > 32) { std::printf("%s🪟 Opening Cece (the app)…%s\n", VERDE, RESET); return 0; }
        }
        std::printf("%s⚠ The app (cece-app.exe) is missing: run the installer again. Meanwhile, the panel in an Edge window.%s\n",
                    AMARILLO, RESET);
#else
        // 🐧🍎 Linux: cece-app (GTK + WebKitGTK).  macOS: ~/Applications/Cece.app (o cece-app suelto).
        const fs::path app = carpeta_del_programa() / "cece-app";
        std::error_code ec;
#if defined(__APPLE__)
        const char * casa = std::getenv("HOME");
        const fs::path paquete = fs::path(casa ? casa : ".") / "Applications" / "Cece.app";
        if (fs::exists(paquete, ec) && !a.tiene("--puerto") && ejecutar({"open", ruta_txt(paquete)}) == 0) {
            std::printf("%s🪟 Opening Cece (the app)…%s\n", VERDE, RESET);
            return 0;
        }
#endif
        if (fs::exists(app, ec)) {
            std::vector<std::string> args = {ruta_txt(app)};
            if (a.tiene("--puerto")) { args.push_back("--puerto"); args.push_back(a.str("--puerto")); }
            std::vector<char *> argv;
            for (auto & x : args) argv.push_back(x.data());
            argv.push_back(nullptr);
            const pid_t h = fork();
            if (h == 0) {  // suelta: sigue abierta aunque se cierre la terminal
                setsid();
                const int nul = open("/dev/null", O_RDWR);
                if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); }
                execv(argv[0], argv.data());
                _exit(127);
            }
            if (h > 0) {
                std::printf("%s🪟 Opening Cece (the app)…%s\n", VERDE, RESET);
                return 0;
            }
        }
        std::printf("%s⚠ The app (cece-app) is missing: run the installer again (on Linux it needs WebKitGTK). Meanwhile, the panel "
                    "in a browser window.%s\n", AMARILLO, RESET);
#endif
    }
    // 🧹 Más RAM y gráfica libres antes de mirar cuánto hay (así el reparto del modelo ya cuenta con ello).
    if (a.orden == "optimizar") {
        optimizar::contar(optimizar::hacer(a.str("--cerrar"), true), true);
        return 0;
    }
    if ((a.orden == "chat" || a.orden == "bench" || a.orden == "servir" || a.orden == "serve" || a.orden == "servidor") && !a.tiene("--sin-optimizar"))
        optimizar::contar(optimizar::hacer(a.str("--cerrar"), false), false);
    Equipo e = detectar_equipo(preferencias_gpu(a, a.orden == "chat" || a.orden == "bench" || a.orden == "equipo" || a.orden == "servir" ||
                                                       a.orden == "serve" || a.orden == "app"));
    if (a.orden == "gpu") {
        const int rc = cmd_gpu(a, e);
        llama_backend_free();
        return rc;
    }
    if (e.gpus_a_mano || e.gpus.size() > 1) identificar_gpus(e);
    avisar_gpus(e, a.orden == "chat" || a.orden == "bench");
    medir_sitio_otra_vez(e);
    if (g_perfil) {
        limitar_equipo(e, *g_perfil);
        if (a.orden == "chat" || a.orden == "bench" || a.orden == "analizar") anunciar_perfil();
    }
    // Medir la RAM y la conexión con la gráfica (una vez; se guarda en equipo.json).
    const bool servir = a.orden == "servir" || a.orden == "serve" || a.orden == "servidor" || a.orden == "app";
    if (a.orden == "chat" || a.orden == "analizar" || a.orden == "instalar" || a.orden == "install" || a.orden == "equipo" || a.orden == "cuestionario" ||
        a.orden == "bench" || servir)
        medir_equipo(e, a.tiene("--medir"), true);
    if ((a.orden == "chat" || a.orden == "bench") && !a.tiene("--sin-revisar") && !a.tiene("--cpu")) revisar_al_arrancar();
    int rc = 0;
    if (servir) rc = cmd_servir(a, e);
    else if (a.orden == "chat") rc = cmd_chat(a, e);
    else if (a.orden == "bench") rc = cmd_bench(a, e);
    else if (a.orden == "__probar-vision") rc = probar_vision_aqui(a, e);
    else if (a.orden == "cuestionario") rc = contar_usos(usos, a, e);
    else if (a.orden == "modelos") rc = cmd_modelos();
    else if (a.orden == "instalar" || a.orden == "install") {
        if (a.tiene("--conexiones")) g_conexiones_orden = (int) a.num("--conexiones", 0);
        std::string que;  // (junto: un enlace de Markdown sin comillas llega en varios trozos)
        for (const auto & x : a.sueltos) que += (que.empty() ? "" : " ") + x;
        if (!que.empty() && limpiar_pegado(que).empty()) {  // «install gguf:» a secas: se pega aquí, donde la terminal no toca ( ) [ ] &
            std::printf("🔗 Paste the link of the model and press Enter: ");
            std::fflush(stdout);
            if (!leer_linea(que)) que.clear();
        }
        if (recortar(que).empty()) { std::printf("Usage: cece-local-ai-run install <model|hf:repo[:CUANT]|file.gguf|gguf: LINK>\n"); rc = 1; }
        else {
            const fs::path dir = carpeta_modelos();
            rc = instalar(que, a, e).ok ? 0 : 1;
            if (rc == 0 && con_disco) recordar_carpeta(dir);  // 💽 (--disk solo para este: que se siga mirando ahí)
        }
    } else if (a.orden == "analizar") rc = cmd_analizar(a, e);
    else if (a.orden == "buscar") rc = cmd_buscar(a);
    else if (a.orden == "chats") {
        if (!a.sueltos.empty() && minus(a.sueltos[0]) == "borrar" && a.sueltos.size() > 1) {
            std::string cid;
            rc = resolver_chat(a.sueltos[1], cid) && borrar_chat(cid) ? 0 : 1;
            if (rc == 0) borrar_contextos(cid);
            std::printf(rc == 0 ? "✓ Deleted.\n" : "✗ I can't find that chat.\n");
        } else {
            std::printf("\n%s💬 Saved chats%s %s(%s)%s\n", NEGRITA, RESET, TENUE, ruta_txt(carpeta_chats()).c_str(), RESET);
            imprimir_chats(listar_chats());
            std::printf("\n   Go on with one: %scece-local-ai-run chat --continue N%s\n", CIAN, RESET);
        }
    } else if (a.orden == "equipo") rc = cmd_equipo(e);
    else if (a.orden == "graficas" || a.orden == "gráficas" || a.orden == "controladores") rc = cmd_graficas();
    else if (a.orden == "actualizar" || a.orden == "update") rc = cmd_actualizar(a);
    else if (a.orden == "usar") {
        fs::path f;
        std::string id;
        bool en_cat = false;
        Destino d;
        if (!a.sueltos.empty() && destino_de_texto(a.sueltos[0], d)) id = d.id();
        if (id.empty() && (a.sueltos.empty() || !resolver_modelo(a.sueltos[0], f, id, en_cat))) { std::printf("%s✗ That model isn't installed.%s\n", ROJO, RESET); rc = 1; }
        else { json c = cargar_config(); c["modelo"] = id; guardar_config(c); std::printf("%s✓ Default model: %s%s\n", VERDE, id.c_str(), RESET); }
    } else if (a.orden == "desinstalar") rc = cmd_desinstalar(a);
    else if (a.orden == "engram" || a.orden == "diccionario") rc = cmd_engram(a);
    else if (a.orden == "dflash") rc = cmd_dflash(a);
    else { ayuda(); rc = 1; }
    if (rc != 0 && a.tiene("--datos-de")) {  // (la ventana de administrador se cierra sola: que se pueda leer el error)
        std::printf("\nPress Enter to close this window… ");
        std::fflush(stdout);
        std::string x;
        leer_linea(x);
    }
    llama_backend_free();
    return rc;
}
