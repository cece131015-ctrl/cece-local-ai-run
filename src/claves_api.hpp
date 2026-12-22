// claves_api.hpp - 🔑 API keys for cece's own API (cece serve): other programs on this computer, your network or your
// phone use them as «Authorization: Bearer KEY» (OpenAI) or «x-api-key: KEY» (Anthropic).
//
// Only a SHA-256 of each key is stored (UserAndChats/claves-api.json is never enough to use the API); the key itself is
// shown once, when it is created.  Revoking one deletes it.  With no keys, only this computer can use the API.
#pragma once

#include "util.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <mutex>
#include <random>

namespace cece {

// SHA-256 (FIPS 180-4), small and without dependencies.
inline std::string sha256_hex(const std::string & datos) {
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
        0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
        0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
        0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
        0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
        0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::string m = datos;
    const uint64_t bits = (uint64_t) datos.size() * 8;
    m += (char) 0x80;
    while (m.size() % 64 != 56) m += (char) 0;
    for (int i = 7; i >= 0; --i) m += (char) ((bits >> (i * 8)) & 0xff);
    auto rotr = [](uint32_t x, int n) { return (x >> n) | (x << (32 - n)); };
    for (size_t off = 0; off < m.size(); off += 64) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = ((uint32_t) (uint8_t) m[off + i * 4] << 24) | ((uint32_t) (uint8_t) m[off + i * 4 + 1] << 16) |
                   ((uint32_t) (uint8_t) m[off + i * 4 + 2] << 8) | (uint32_t) (uint8_t) m[off + i * 4 + 3];
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25), ch = (e & f) ^ (~e & g);
            const uint32_t t1 = hh + S1 + ch + k[i] + w[i];
            const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22), maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    static const char * hex = "0123456789abcdef";
    std::string r;
    for (uint32_t x : h)
        for (int i = 7; i >= 0; --i) r += hex[(x >> (i * 4)) & 0xf];
    return r;
}

// Compares without stopping at the first different byte (so timing says nothing about the key).
inline bool iguales_seguro(const std::string & a, const std::string & b) {
    if (a.size() != b.size()) return false;
    unsigned char d = 0;
    for (size_t i = 0; i < a.size(); ++i) d |= (unsigned char) (a[i] ^ b[i]);
    return d == 0;
}

class ClavesApi {
  public:
    static ClavesApi & una() {
        static ClavesApi c;
        return c;
    }
    fs::path archivo() const { return carpeta_usuario() / "claves-api.json"; }

    struct Nueva {
        std::string id, nombre, clave;
    };
    // Creates a key: «cece-» + 40 random hex characters.  Only its SHA-256 is kept.
    Nueva crear(const std::string & nombre_in) {
        std::lock_guard<std::mutex> l(mu_);
        cargar();
        std::random_device rd;
        static const char * hex = "0123456789abcdef";
        std::string clave = "cece-", id;
        for (int i = 0; i < 40; ++i) clave += hex[rd() & 0xf];
        for (int i = 0; i < 12; ++i) id += hex[rd() & 0xf];
        std::string nombre = recortar(nombre_in);
        if (nombre.empty()) nombre = "key";
        if (nombre.size() > 80) nombre.resize(80);
        lista_.push_back({{"id", id}, {"nombre", nombre}, {"hash", sha256_hex(clave)}, {"prefijo", clave.substr(0, 9)},
                          {"creada", ahora()}, {"usada", ""}});
        guardar();
        return {id, nombre, clave};
    }
    bool borrar(const std::string & id) {
        std::lock_guard<std::mutex> l(mu_);
        cargar();
        for (size_t i = 0; i < lista_.size(); ++i)
            if (lista_[i].value("id", "") == id) {
                lista_.erase(lista_.begin() + (std::ptrdiff_t) i);
                guardar();
                return true;
            }
        return false;
    }
    // The list without the hashes (for the panel and `api-keys list`).
    nlohmann::json listar() {
        std::lock_guard<std::mutex> l(mu_);
        cargar();
        nlohmann::json a = nlohmann::json::array();
        for (const auto & x : lista_)
            a.push_back({{"id", x.value("id", "")}, {"nombre", x.value("nombre", "")}, {"prefijo", x.value("prefijo", "")},
                         {"creada", x.value("creada", "")}, {"usada", x.value("usada", "")}});
        return a;
    }
    bool hay() {
        std::lock_guard<std::mutex> l(mu_);
        cargar();
        return !lista_.empty();
    }
    // Is it one of the keys?  (Notes when it was last used, at most once a minute on disk.)
    bool valida(const std::string & clave) {
        if (clave.size() < 20 || clave.size() > 200) return false;
        const std::string h = sha256_hex(clave);
        std::lock_guard<std::mutex> l(mu_);
        cargar();
        for (auto & x : lista_)
            if (iguales_seguro(x.value("hash", ""), h)) {
                const auto t = std::chrono::steady_clock::now();
                if (t - ultimo_guardado_ > std::chrono::minutes(1)) {
                    x["usada"] = ahora();
                    guardar();
                    ultimo_guardado_ = t;
                }
                return true;
            }
        return false;
    }

  private:
    std::mutex mu_;
    std::vector<nlohmann::json> lista_;
    fs::file_time_type leido_{};
    bool cargado_ = false;
    std::chrono::steady_clock::time_point ultimo_guardado_{};

    static std::string ahora() {
        const std::time_t t = std::time(nullptr);
        char b[32];
        std::tm tm{};
#if defined(_WIN32)
        localtime_s(&tm, &t);
#else
        localtime_r(&t, &tm);
#endif
        std::strftime(b, sizeof b, "%Y-%m-%d %H:%M", &tm);
        return b;
    }
    // Rereads the file if it changed (another cece, or `api-keys` from a terminal while the server runs).
    void cargar() {
        std::error_code ec;
        const auto t = fs::last_write_time(archivo(), ec);
        if (ec) { lista_.clear(); cargado_ = true; return; }
        if (cargado_ && t == leido_) return;
        std::string txt;
        lista_.clear();
        if (leer_archivo(archivo(), txt)) {
            const auto j = nlohmann::json::parse(txt, nullptr, false);
            if (j.is_array())
                for (const auto & x : j)
                    if (x.is_object() && x.contains("hash")) lista_.push_back(x);
        }
        leido_ = t;
        cargado_ = true;
    }
    void guardar() {
        std::error_code ec;
        fs::create_directories(archivo().parent_path(), ec);
        escribir_archivo(archivo(), nlohmann::json(lista_).dump(2));
        leido_ = fs::last_write_time(archivo(), ec);
    }
};

}  // namespace cece
