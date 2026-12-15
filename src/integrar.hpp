// integrar.hpp - 🔌 conectar herramientas de programación al servidor local (cece servir): Claude Code, Codex,
// OpenCode y VS Code (Continue y la extensión de Claude Code).  `integrar X` enseña lo que hay que poner;
// `integrar X --escribir` lo escribe en su archivo de configuración (añadiendo, sin borrar lo que hay).
#pragma once

#include "util.hpp"

#include <nlohmann/json.hpp>

namespace cece {

struct Integracion {
    std::string id, nombre, archivo, formato, texto, nota;
};

inline fs::path carpeta_casa() {
#if defined(_WIN32)
    const std::string u = entorno("USERPROFILE");
#else
    const std::string u = entorno("HOME");
#endif
    return ruta(u);
}

inline std::vector<Integracion> integraciones(const std::string & base, const std::string & clave, const std::string & modelo_in) {
    const std::string modelo = modelo_in.empty() ? "auto" : modelo_in;
    const std::string token = clave.empty() ? "cece-local" : clave;
    std::vector<Integracion> v;
    {
        Integracion x;
        x.id = "claude-code";
        x.nombre = "Claude Code";
        x.archivo = ruta_txt(carpeta_casa() / ".claude" / "settings.json");
        x.formato = "json";
        nlohmann::ordered_json j = {{"env", {{"ANTHROPIC_BASE_URL", base}, {"ANTHROPIC_AUTH_TOKEN", token}, {"ANTHROPIC_MODEL", modelo},
                                             {"ANTHROPIC_DEFAULT_HAIKU_MODEL", modelo}, {"CLAUDE_CODE_ENABLE_GATEWAY_MODEL_DISCOVERY", "1"}}}};
        x.texto = j.dump(2);
        x.nota = "Usa la API de Anthropic (/v1/messages) del servidor.  En la extensión de VS Code, las mismas variables van en "
                 "«claudeCode.environmentVariables» de los ajustes de usuario.";
        v.push_back(x);
    }
    {
        Integracion x;
        x.id = "codex";
        x.nombre = "Codex (CLI y extensión)";
        x.archivo = ruta_txt(carpeta_casa() / ".codex" / "config.toml");
        x.formato = "toml";
        x.texto = "model = \"" + modelo + "\"\nmodel_provider = \"cece\"\n\n[model_providers.cece]\nname = \"cece-local-ai-run\"\nbase_url = \"" +
                  base + "/v1\"\nenv_key = \"CECE_API_KEY\"\nwire_api = \"responses\"\n";
        x.nota = "Usa la API Responses (/v1/responses).  Antes de abrir Codex: CECE_API_KEY=" + token + " (cualquier texto si el servidor no pide clave).";
        v.push_back(x);
    }
    {
        Integracion x;
        x.id = "opencode";
        x.nombre = "OpenCode";
        x.archivo = ruta_txt(carpeta_casa() / ".config" / "opencode" / "opencode.json");
        x.formato = "json";
        nlohmann::ordered_json j = {{"$schema", "https://opencode.ai/config.json"},
                                    {"provider", {{"cece", {{"npm", "@ai-sdk/openai-compatible"}, {"name", "cece-local-ai-run"},
                                                            {"options", {{"baseURL", base + "/v1"}, {"apiKey", token}}},
                                                            {"models", {{modelo, {{"name", modelo}}}, {"auto", {{"name", "auto (router)"}}}}}}}}},
                                    {"model", "cece/" + modelo}};
        x.texto = j.dump(2);
        x.nota = "Usa la API de OpenAI (/v1/chat/completions).  Elige el modelo con /models dentro de OpenCode.";
        v.push_back(x);
    }
    {
        Integracion x;
        x.id = "vscode";
        x.nombre = "VS Code (Continue)";
        x.archivo = ruta_txt(carpeta_casa() / ".continue" / "config.yaml");
        x.formato = "yaml";
        x.texto = "name: cece\nversion: 1.0.0\nschema: v1\nmodels:\n  - name: cece " + modelo + "\n    provider: openai\n    model: " + modelo +
                  "\n    apiBase: " + base + "/v1\n    apiKey: " + token + "\n    roles: [chat, edit, apply, autocomplete]\n";
        x.nota = "Extensión Continue.  Otras extensiones (Cline, Roo Code, Copilot con modelo propio…): proveedor «OpenAI compatible» con la "
                 "dirección " + base + "/v1.";
        v.push_back(x);
    }
    {
        Integracion x;
        x.id = "openai";
        x.nombre = "Cualquier programa compatible con OpenAI";
        x.formato = "env";
        x.texto = "OPENAI_BASE_URL=" + base + "/v1\nOPENAI_API_KEY=" + token + "\n";
        x.nota = "Para SDKs y programas que leen esas variables.";
        v.push_back(x);
    }
    return v;
}

inline nlohmann::json integraciones_json(const std::string & base, const std::string & clave, const std::string & modelo) {
    nlohmann::json a = nlohmann::json::array();
    for (const auto & x : integraciones(base, clave, modelo))
        a.push_back({{"id", x.id}, {"nombre", x.nombre}, {"archivo", x.archivo}, {"formato", x.formato}, {"texto", x.texto}, {"nota", x.nota}});
    return a;
}

// Escribe la integración en su archivo, mezclando con lo que ya hay (JSON) o añadiendo el bloque (TOML/YAML) si no está.
inline bool escribir_integracion(const Integracion & x, std::string & msg) {
    if (x.archivo.empty()) { msg = "esta no tiene archivo: pon las variables en tu terminal"; return false; }
    const fs::path f = ruta(x.archivo);
    std::error_code ec;
    fs::create_directories(f.parent_path(), ec);
    std::string antes;
    const bool habia = leer_archivo(f, antes);
    if (habia) escribir_archivo(ruta(x.archivo + ".antes-de-cece"), antes);  // copia de seguridad
    if (x.formato == "json") {
        nlohmann::ordered_json a = habia ? nlohmann::ordered_json::parse(antes, nullptr, false) : nlohmann::ordered_json::object();
        if (a.is_discarded() || !a.is_object()) { msg = "el archivo no es JSON válido (no lo toco): " + x.archivo; return false; }
        a.merge_patch(nlohmann::ordered_json::parse(x.texto));
        if (!escribir_archivo(f, a.dump(2))) { msg = "no pude escribir " + x.archivo; return false; }
    } else if (x.formato == "toml") {
        if (contiene(antes, "[model_providers.cece]")) { msg = "ya estaba en " + x.archivo + " (no lo cambio)"; return true; }
        // model y model_provider tienen que ir antes de las tablas: si ya hay otros, se dejan y solo se añade el proveedor.
        std::string nuevo;
        if (contiene(antes, "\nmodel_provider") || empieza(antes, "model_provider") || contiene(antes, "\nmodel =") || empieza(antes, "model ="))
            nuevo = antes + "\n" + x.texto.substr(x.texto.find("[model_providers.cece]"));
        else nuevo = x.texto.substr(0, x.texto.find("[model_providers.cece]")) + antes + "\n" + x.texto.substr(x.texto.find("[model_providers.cece]"));
        if (!escribir_archivo(f, nuevo)) { msg = "no pude escribir " + x.archivo; return false; }
    } else if (x.formato == "yaml") {
        if (habia) { msg = "ya tienes " + x.archivo + ": añade a mano el modelo de arriba (no mezclo YAML)"; return false; }
        if (!escribir_archivo(f, x.texto)) { msg = "no pude escribir " + x.archivo; return false; }
    } else {
        msg = "pon esas variables en tu terminal";
        return false;
    }
    msg = "escrito en " + x.archivo + (habia ? " (copia del anterior: " + x.archivo + ".antes-de-cece)" : "");
    return true;
}

}  // namespace cece
