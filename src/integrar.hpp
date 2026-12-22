// integrar.hpp - 🔌 connect coding tools to the local server (cece serve): Claude Code, Codex, OpenCode, VS Code
// (Continue) and Aider.  cece is always added as an EXTRA option: their usual account stays the default.
//
//   Claude Code  a launcher «cece-claude» (claude with ANTHROPIC_BASE_URL pointing at cece); `claude` is untouched
//   Codex        a provider and a profile in ~/.codex/config.toml: `codex --profile cece` (or the «cece-codex» launcher)
//   OpenCode     a provider «cece» in opencode.json (pick it with /models); the default model is not changed
//   Continue     its config.yaml, only if it doesn't exist yet
//   Aider        a launcher «cece-aider»
//
// `integrate X` shows what to add; `integrate X --write` writes it (merging, never deleting); `integrate --auto` connects
// every installed tool that isn't connected yet (the installer runs it when installing and updating).
#pragma once

#include "util.hpp"

#include <nlohmann/json.hpp>

namespace cece {

struct Integracion {
    std::string id, nombre, archivo, formato, texto, nota;
    bool instalado = false;   // the tool is on this computer
    bool conectado = false;   // cece is already one of its options
};

inline fs::path carpeta_casa() {
#if defined(_WIN32)
    const std::string u = entorno("USERPROFILE");
#else
    const std::string u = entorno("HOME");
#endif
    return ruta(u);
}

// Is `nombre` a program in the PATH?  (On Windows also with .exe, .cmd, .bat or .ps1.)
inline bool programa_en_path(const std::string & nombre) {
#if defined(_WIN32)
    const char sep = ';';
    const std::vector<std::string> ext = {".exe", ".cmd", ".bat", ".ps1", ""};
#else
    const char sep = ':';
    const std::vector<std::string> ext = {""};
#endif
    const std::string p = entorno("PATH");
    size_t i = 0;
    while (i <= p.size()) {
        size_t j = p.find(sep, i);
        if (j == std::string::npos) j = p.size();
        const std::string d = p.substr(i, j - i);
        if (!d.empty())
            for (const auto & e : ext) {
                std::error_code ec;
                if (fs::is_regular_file(ruta(d) / ruta(nombre + e), ec)) return true;
            }
        i = j + 1;
    }
    return false;
}

inline bool existe_ruta(const fs::path & p) {
    std::error_code ec;
    return fs::exists(p, ec);
}

// A launcher script next to cece (which is in the PATH): sets the environment and runs the program.
inline std::string texto_lanzador(const std::vector<std::pair<std::string, std::string>> & env, const std::string & orden) {
    std::string t;
#if defined(_WIN32)
    t = "@echo off\r\nrem Made by cece-local-ai-run: runs " + orden + " with your local models (cece serve).\r\nsetlocal\r\n";
    for (const auto & [k, v] : env) t += "set \"" + k + "=" + v + "\"\r\n";
    t += orden + " %*\r\n";
#else
    t = "#!/bin/sh\n# Made by cece-local-ai-run: runs " + orden + " with your local models (cece serve).\n";
    for (const auto & [k, v] : env) t += "export " + k + "='" + v + "'\n";
    t += "exec " + orden + " \"$@\"\n";
#endif
    return t;
}
inline std::string nombre_lanzador(const std::string & n) {
#if defined(_WIN32)
    return n + ".cmd";
#else
    return n;
#endif
}

inline std::vector<Integracion> integraciones(const std::string & base, const std::string & clave, const std::string & modelo_in,
                                              const fs::path & carpeta_lanzadores = fs::path()) {
    const std::string modelo = modelo_in.empty() ? "auto" : modelo_in;
    const std::string token = clave.empty() ? "cece-local" : clave;
    const fs::path casa = carpeta_casa();
    std::vector<Integracion> v;
    {
        Integracion x;
        x.id = "claude-code";
        x.nombre = "Claude Code";
        x.formato = "lanzador";
        if (!carpeta_lanzadores.empty()) x.archivo = ruta_txt(carpeta_lanzadores / ruta(nombre_lanzador("cece-claude")));
        x.texto = texto_lanzador({{"ANTHROPIC_BASE_URL", base}, {"ANTHROPIC_AUTH_TOKEN", token}, {"ANTHROPIC_MODEL", modelo},
                                  {"ANTHROPIC_DEFAULT_HAIKU_MODEL", modelo}, {"CLAUDE_CODE_ENABLE_GATEWAY_MODEL_DISCOVERY", "1"}},
                                 "claude");
        x.nota = "Run «cece-claude» to use Claude Code with your local models (Anthropic API, /v1/messages); «claude» keeps "
                 "using your account.  In the VS Code extension, the same variables go in «claudeCode.environmentVariables».";
        x.instalado = programa_en_path("claude") || existe_ruta(casa / ".claude");
        x.conectado = !x.archivo.empty() && existe_ruta(ruta(x.archivo));
        v.push_back(x);
    }
    {
        Integracion x;
        x.id = "codex";
        x.nombre = "Codex (CLI and extension)";
        x.archivo = ruta_txt(casa / ".codex" / "config.toml");
        x.formato = "toml";
        x.texto = "[model_providers.cece]\nname = \"cece-local-ai-run\"\nbase_url = \"" + base + "/v1\"\nenv_key = \"CECE_API_KEY\"\n"
                  "wire_api = \"responses\"\n\n[profiles.cece]\nmodel = \"" + modelo + "\"\nmodel_provider = \"cece\"\n";
        x.nota = "Responses API (/v1/responses).  Use it with «codex --profile cece» (or «cece-codex»); plain «codex» keeps your "
                 "account.  CECE_API_KEY=" + token + " (any text if the server asks for no key).";
        x.instalado = programa_en_path("codex") || existe_ruta(casa / ".codex");
        std::string t;
        x.conectado = leer_archivo(ruta(x.archivo), t) && contiene(t, "[profiles.cece]");
        v.push_back(x);
    }
    {
        Integracion x;
        x.id = "opencode";
        x.nombre = "OpenCode";
        x.archivo = ruta_txt(casa / ".config" / "opencode" / "opencode.json");
        x.formato = "json";
        nlohmann::ordered_json j = {{"$schema", "https://opencode.ai/config.json"},
                                    {"provider", {{"cece", {{"npm", "@ai-sdk/openai-compatible"}, {"name", "cece-local-ai-run"},
                                                            {"options", {{"baseURL", base + "/v1"}, {"apiKey", token}}},
                                                            {"models", {{modelo, {{"name", modelo}}}, {"auto", {{"name", "auto (router)"}}}}}}}}}};
        x.texto = j.dump(2);
        x.nota = "OpenAI API (/v1/chat/completions).  Pick «cece» with /models inside OpenCode; your default model doesn't change.";
        x.instalado = programa_en_path("opencode") || existe_ruta(casa / ".config" / "opencode");
        std::string t;
        if (leer_archivo(ruta(x.archivo), t)) {
            const auto a = nlohmann::ordered_json::parse(t, nullptr, false);
            x.conectado = a.is_object() && a.contains("provider") && a["provider"].is_object() && a["provider"].contains("cece");
        }
        v.push_back(x);
    }
    {
        Integracion x;
        x.id = "vscode";
        x.nombre = "VS Code (Continue)";
        x.archivo = ruta_txt(casa / ".continue" / "config.yaml");
        x.formato = "yaml";
        x.texto = "name: cece\nversion: 1.0.0\nschema: v1\nmodels:\n  - name: cece " + modelo + "\n    provider: openai\n    model: " + modelo +
                  "\n    apiBase: " + base + "/v1\n    apiKey: " + token + "\n    roles: [chat, edit, apply, autocomplete]\n";
        x.nota = "Continue extension.  Other extensions (Cline, Roo Code, Copilot with your own model…): «OpenAI compatible» provider "
                 "at " + base + "/v1.";
        x.instalado = existe_ruta(casa / ".continue");
        std::string t;
        x.conectado = leer_archivo(ruta(x.archivo), t) && contiene(t, base + "/v1");
        v.push_back(x);
    }
    {
        Integracion x;
        x.id = "aider";
        x.nombre = "Aider";
        x.formato = "lanzador";
        if (!carpeta_lanzadores.empty()) x.archivo = ruta_txt(carpeta_lanzadores / ruta(nombre_lanzador("cece-aider")));
        x.texto = texto_lanzador({{"OPENAI_API_BASE", base + "/v1"}, {"OPENAI_API_KEY", token}}, "aider --model openai/" + modelo);
        x.nota = "Run «cece-aider» to use Aider with your local models; «aider» keeps your settings.";
        x.instalado = programa_en_path("aider");
        x.conectado = !x.archivo.empty() && existe_ruta(ruta(x.archivo));
        v.push_back(x);
    }
    {
        Integracion x;
        x.id = "openai";
        x.nombre = "Any OpenAI-compatible program";
        x.formato = "env";
        x.texto = "OPENAI_BASE_URL=" + base + "/v1\nOPENAI_API_KEY=" + token + "\n";
        x.nota = "For SDKs and programs that read those variables.";
        v.push_back(x);
    }
    return v;
}

inline nlohmann::json integraciones_json(const std::string & base, const std::string & clave, const std::string & modelo,
                                         const fs::path & carpeta_lanzadores = fs::path()) {
    nlohmann::json a = nlohmann::json::array();
    for (const auto & x : integraciones(base, clave, modelo, carpeta_lanzadores)) {
        nlohmann::json j = {{"id", x.id}, {"nombre", x.nombre}, {"archivo", x.archivo}, {"formato", x.formato}, {"texto", x.texto}, {"nota", x.nota}};
        if (x.formato != "env") { j["instalado"] = x.instalado; j["conectado"] = x.conectado; }
        a.push_back(j);
    }
    return a;
}

// Writes the integration, merging with what is there (JSON) or adding the block (TOML) if it isn't.  A backup of the old
// file is kept next to it (.before-cece).  Never changes the tool's default.
inline bool escribir_integracion(const Integracion & x, std::string & msg) {
    if (x.archivo.empty()) { msg = "this one has no file: set the variables in your terminal"; return false; }
    const fs::path f = ruta(x.archivo);
    std::error_code ec;
    fs::create_directories(f.parent_path(), ec);
    std::string antes;
    const bool habia = leer_archivo(f, antes);
    if (x.formato == "lanzador") {
        if (!escribir_archivo(f, x.texto)) { msg = "couldn't write " + x.archivo; return false; }
#if !defined(_WIN32)
        fs::permissions(f, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec | fs::perms::others_read |
                               fs::perms::others_exec, fs::perm_options::replace, ec);
#endif
        msg = "launcher " + x.archivo;
        return true;
    }
    if (habia) escribir_archivo(ruta(x.archivo + ".before-cece"), antes);  // backup
    if (x.formato == "json") {
        nlohmann::ordered_json a = habia ? nlohmann::ordered_json::parse(antes, nullptr, false) : nlohmann::ordered_json::object();
        if (a.is_discarded() || !a.is_object()) { msg = "the file isn't valid JSON (left untouched): " + x.archivo; return false; }
        a.merge_patch(nlohmann::ordered_json::parse(x.texto));
        if (!escribir_archivo(f, a.dump(2))) { msg = "couldn't write " + x.archivo; return false; }
    } else if (x.formato == "toml") {
        // Tables go at the end of the file: the top-level model and model_provider (the user's default) are not touched.
        std::string nuevo = antes;
        auto bloque = [&](const char * cab) {
            const size_t i = x.texto.find(cab);
            const size_t j = x.texto.find("\n[", i + 1);
            std::string b = x.texto.substr(i, j == std::string::npos ? std::string::npos : j + 1 - i);
            while (!b.empty() && b.back() == '\n') b.pop_back();
            return b + "\n";
        };
        if (!contiene(antes, "[model_providers.cece]")) nuevo += (nuevo.empty() || nuevo.back() == '\n' ? "\n" : "\n\n") + bloque("[model_providers.cece]");
        if (!contiene(antes, "[profiles.cece]")) nuevo += (nuevo.empty() || nuevo.back() == '\n' ? "\n" : "\n\n") + bloque("[profiles.cece]");
        if (nuevo == antes) { msg = "already in " + x.archivo + " (unchanged)"; return true; }
        if (!escribir_archivo(f, nuevo)) { msg = "couldn't write " + x.archivo; return false; }
    } else if (x.formato == "yaml") {
        if (habia) { msg = "you already have " + x.archivo + ": add the model above by hand (cece doesn't merge YAML)"; return false; }
        if (!escribir_archivo(f, x.texto)) { msg = "couldn't write " + x.archivo; return false; }
    } else {
        msg = "set those variables in your terminal";
        return false;
    }
    msg = "written to " + x.archivo + (habia ? " (backup of the old one: " + x.archivo + ".before-cece)" : "");
    return true;
}

// Codex also gets a «cece-codex» launcher (codex --profile cece with the key).
inline void lanzador_codex(const fs::path & carpeta, const std::string & clave) {
    if (carpeta.empty()) return;
    escribir_archivo(carpeta / ruta(nombre_lanzador("cece-codex")),
                     texto_lanzador({{"CECE_API_KEY", clave.empty() ? "cece-local" : clave}}, "codex --profile cece"));
#if !defined(_WIN32)
    std::error_code ec;
    fs::permissions(carpeta / "cece-codex", fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec | fs::perms::others_read |
                                                 fs::perms::others_exec, fs::perm_options::replace, ec);
#endif
}

}  // namespace cece
