// mcp.hpp - 🔌 `cece mcp`: cece's plugins for other programs, over the Model Context Protocol (stdio: one JSON per line).
// For any program that takes MCP servers (the other way round, others' plugins inside cece: mcp_cliente.hpp).
#pragma once

#include "plugins.hpp"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <iostream>

#if defined(_WIN32)
#  include <fcntl.h>
#  include <io.h>
#endif

namespace cece {

inline int servir_mcp(const std::string & version) {
    using json = nlohmann::json;
#if defined(_WIN32)
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    const auto decir = [](const json & j) {
        const std::string s = j.dump(-1, ' ', false, json::error_handler_t::replace) + "\n";
        std::fwrite(s.data(), 1, s.size(), stdout);
        std::fflush(stdout);
    };
    std::string l;
    while (std::getline(std::cin, l)) {
        l = recortar(l);
        if (l.empty()) continue;
        const json q = json::parse(l, nullptr, false);
        if (!q.is_object()) { decir({{"jsonrpc", "2.0"}, {"id", nullptr}, {"error", {{"code", -32700}, {"message", "that isn't JSON"}}}}); continue; }
        if (!q.contains("id")) continue;  // (a notification: nothing to answer)
        const std::string m = q.contains("method") && q["method"].is_string() ? q["method"].get<std::string>() : "";
        const json p = q.contains("params") && q["params"].is_object() ? q["params"] : json::object();
        json r = {{"jsonrpc", "2.0"}, {"id", q["id"]}};
        if (m == "initialize") {
            const std::string v = p.contains("protocolVersion") && p["protocolVersion"].is_string() ? p["protocolVersion"].get<std::string>() : "2025-06-18";
            r["result"] = {{"protocolVersion", v}, {"capabilities", {{"tools", json::object()}}}, {"serverInfo", {{"name", "cece"}, {"version", version}}}};
        } else if (m == "ping") {
            r["result"] = json::object();
        } else if (m == "tools/list") {
            json a = json::array();
            for (const auto & h : cargar_plugins(false)) {  // (read every time: a new plugin shows up without restarting)
                if (h.integrada || !h.falta.empty()) continue;
                json props = json::object();
                for (const auto & [k, d] : h.parametros.items()) props[k] = {{"type", json::array({"string", "number", "boolean"})}, {"description", d.is_string() ? d.get<std::string>() : d.dump()}};
                a.push_back({{"name", h.nombre}, {"description", h.descripcion}, {"inputSchema", {{"type", "object"}, {"properties", props}}}});
            }
            r["result"] = {{"tools", a}};
        } else if (m == "tools/call") {
            LlamadaPlugin ll;
            if (p.contains("name") && p["name"].is_string()) ll.nombre = p["name"].get<std::string>();
            if (p.contains("arguments") && p["arguments"].is_object()) ll.args = p["arguments"];
            std::vector<HerramientaPlugin> v;
            for (auto & h : cargar_plugins(false)) if (!h.integrada) v.push_back(h);
            const std::string t = plugins_ejecutar(v, ll);
            r["result"] = {{"content", json::array({{{"type", "text"}, {"text", t}}})}, {"isError", empieza(t, "error")}};
        } else {
            r["error"] = {{"code", -32601}, {"message", "I don't know «" + m + "»"}};
        }
        decir(r);
    }
    return 0;
}

}  // namespace cece
