// video.hpp - 🎬 Vídeos para que los vea cualquier modelo que vea imágenes.
//
// Los modelos no abren un .mp4: se les enseñan fotogramas repartidos por todo el vídeo, en orden y con su minuto.  Van
// juntos en láminas (de 2x2, o de 3x3 si es largo): hasta 27 fotogramas en 3 imágenes, que es lo que admite el proveedor
// que menos.  Se saltan de uno a otro sin leer lo de en medio: tarda lo mismo con un clip que con una película.
// Los saca ffmpeg, en este equipo; el vídeo no sale de aquí (al proveedor, si usas uno, van solo las láminas).
#pragma once

#include "agentes.hpp"
#include "imagenes.hpp"
#include "util.hpp"

#include <regex>
#include <string>
#include <vector>

namespace cece::adjuntos {

inline constexpr const char * kFaltaFfmpeg = "watching videos needs ffmpeg (Windows: winget install Gyan.FFmpeg · Mac: brew install ffmpeg · "
                                             "Linux: apt install ffmpeg)";
inline bool hay_ffmpeg() { return hay_programa(std::string("ffmpeg"), fs::current_path()); }

inline std::string cabecera(const fs::path & p, size_t n = 1024) {
    std::ifstream f(p, std::ios::binary);
    std::string d(n, '\0');
    f.read(d.data(), (std::streamsize) n);
    d.resize((size_t) std::max<std::streamsize>(0, f.gcount()));
    return d;
}

// ¿Es un vídeo?  Por sus primeros bytes («.ts» también es TypeScript, y el nombre puede no decirlo).
inline bool parece_video(const std::string & d) {
    auto es = [&](const char * m, size_t n, size_t desde = 0) { return d.size() >= desde + n && d.compare(desde, n, m, n) == 0; };
    if (es("ftyp", 4, 4)) {
        const std::string marca = d.size() >= 12 ? d.substr(8, 4) : "";
        for (const char * x : {"heic", "heix", "heim", "heis", "mif1", "msf1", "avif", "avis", "M4A ", "M4B ", "crx "}) if (marca == x) return false;
        return true;
    }
    for (const char * x : {"moov", "mdat", "wide", "pnot"}) if (es(x, 4, 4)) return true;               // QuickTime antiguo
    if (es("\x1A\x45\xDF\xA3", 4)) return true;                                                            // MKV, WebM
    if (es("RIFF", 4) && es("AVI ", 4, 8)) return true;
    if (es("\0\0\x01\xBA", 4) || es("\0\0\x01\xB3", 4) || es("FLV\x01", 4)) return true;                    // MPEG, FLV
    if (es("\x30\x26\xB2\x75\x8E\x66\xCF\x11", 8)) return true;  // WMV
    if (es("OggS", 4)) return contiene(d, "\x80theora");
    if (d.size() > 400 && ((d[0] == 0x47 && d[188] == 0x47 && d[376] == 0x47) || (d[4] == 0x47 && d[196] == 0x47 && d[388] == 0x47))) return true;  // TS
    return false;
}
// Un GIF que se mueve se ve como un vídeo.
inline bool gif_animado(const std::string & d) {
    if (d.compare(0, 4, "GIF8") != 0) return false;
    const std::string m("\x21\xF9\x04", 3);
    const size_t a = d.find(m);
    return a != std::string::npos && d.find(m, a + 3) != std::string::npos;
}

struct Video {
    bool ok = false, sonido = false;
    double segundos = 0;
    int ancho = 0, alto = 0, fotogramas = 0;
    std::vector<std::string> laminas;   // las imágenes, en la carpeta de adjuntos
    std::string texto, resumen, error;  // texto: lo que se le dice al modelo (qué minuto es cada fotograma)
};

inline std::string minuto(double s, bool decimas) {
    const int t = (int) (decimas ? s : s + 0.5), h = t / 3600, m = t / 60 % 60, x = t % 60;
    std::string r = h ? fmt("%d:%02d:%02d", h, m, x) : fmt("%d:%02d", m, x);
    return decimas ? r + fmt(".%d", (int) (s * 10) % 10) : r;
}

// Lo que dice ffmpeg del archivo: cuánto dura, su tamaño y si suena.
inline bool datos_de_video(const fs::path & p, Video & v) {
    const std::vector<std::string> base = {"ffmpeg", "-hide_banner", "-nostdin", "-protocol_whitelist", "file,crypto", "-i", ruta_txt(p)};
    std::string o;
    correr_con_tiempo(base, fs::temp_directory_path(), 40, o, 200000);  // (sin salida acaba con error: lo que interesa es lo que cuenta)
    static const std::regex dur(R"(Duration: (\d+):(\d+):(\d+(?:\.\d+)?))"), tam(R"([ ,](\d{2,5})x(\d{2,5})[ ,\[])"), giro(R"(rotation of (-?\d+))");
    bool imagen = false;
    for (std::string l : partir(o, '\n')) {
        if (l.size() > 600) l.resize(600);
        std::smatch m;
        if (v.segundos <= 0 && std::regex_search(l, m, dur)) v.segundos = std::stod(m[1]) * 3600 + std::stod(m[2]) * 60 + std::atof(m[3].str().c_str());
        if (contiene(l, "Stream #") && contiene(l, " Audio:")) v.sonido = true;
        if (!imagen && contiene(l, "Stream #") && contiene(l, " Video:") && !contiene(l, "attached pic")) {
            imagen = true;
            l += " ";
            if (std::regex_search(l, m, tam)) { v.ancho = std::atoi(m[1].str().c_str()); v.alto = std::atoi(m[2].str().c_str()); }
        } else if (imagen && std::regex_search(l, m, giro) && std::abs(std::atoi(m[1].str().c_str())) % 180 == 90) {
            std::swap(v.ancho, v.alto);  // (grabado con el móvil de pie)
        }
    }
    if (!imagen) { v.error = contiene(o, "Audio:") ? "it has no picture, only sound" : "ffmpeg can't read it as a video"; return false; }
    if (v.segundos <= 0) {  // (los que graba un navegador no dicen lo que duran)
        std::vector<std::string> a = base;
        a.insert(a.end(), {"-map", "0:v:0", "-c", "copy", "-f", "null", "-"});
        correr_con_tiempo(a, fs::temp_directory_path(), 120, o, 2000000);
        static const std::regex tiempo(R"(time=(\d+):(\d+):(\d+(?:\.\d+)?))");
        for (auto it = std::sregex_iterator(o.begin(), o.end(), tiempo); it != std::sregex_iterator(); ++it)
            v.segundos = std::stod((*it)[1]) * 3600 + std::stod((*it)[2]) * 60 + std::atof((*it)[3].str().c_str());
    }
    return true;
}

// `desde` y `hasta`: solo ese trozo, en segundos (para mirar de cerca).  `max_laminas`: cuántas imágenes como mucho.
inline Video ver_video(const fs::path & p, const std::string & nombre_in = "", double desde = 0, double hasta = 0, int max_laminas = 3) {
    Video v;
    const std::string nombre = nombre_in.empty() ? ruta_txt(p.filename()) : nombre_in;
    if (!hay_ffmpeg()) { v.error = kFaltaFfmpeg; return v; }
    if (!datos_de_video(p, v)) { v.error = nombre + ": " + v.error; return v; }
    const double dura = v.segundos;
    desde = std::clamp(desde, 0.0, std::max(0.0, dura - 0.1));
    hasta = hasta > desde ? std::min(hasta, std::max(dura, desde + 0.1)) : dura;
    const double tramo = std::max(0.0, hasta - desde);
    const int lado_rejilla = tramo > (max_laminas == 1 ? 20 : 300) ? 3 : 2;
    const int laminas = std::min(max_laminas, tramo <= 3 ? 1 : tramo <= 15 ? 2 : 3), por = lado_rejilla * lado_rejilla, n = laminas * por;
    std::error_code ec;
    fs::create_directories(carpeta(), ec);
    const fs::path dir = carpeta() / id_aleatorio("tmp-video-", 10);
    fs::create_directories(dir, ec);
    struct Borrar { fs::path d; ~Borrar() { std::error_code e; fs::remove_all(d, e); } } borrar{dir};
    const std::string lado = std::to_string(lado_rejilla == 2 ? 640 : 480);
    std::vector<double> tiempos;
    std::string salida;
    for (int i = 0; i < n; ++i) {
        const double t = desde + tramo * (i + 0.5) / n;
        const std::string f = fmt("f%02d.jpg", (int) tiempos.size() + 1);
        std::string seg = fmt("%d.%03d", (int) t, (int) (t * 1000) % 1000);
        correr_con_tiempo({"ffmpeg", "-hide_banner", "-loglevel", "error", "-nostdin", "-protocol_whitelist", "file,crypto", "-threads", "2", "-ss", seg, "-i", ruta_txt(p),
                           "-an", "-sn", "-dn", "-frames:v", "1", "-vf", "scale=iw*sar:ih,scale=" + lado + ":" + lado + ":force_original_aspect_ratio=decrease:force_divisible_by=2,setsar=1",
                           "-pix_fmt", "yuvj420p", "-q:v", "3", "-y", f}, dir, 60, salida);
        if (fs::exists(dir / f, ec) && fs::file_size(dir / f, ec) > 0) tiempos.push_back(t);
        else if (i >= 3 && tiempos.empty()) break;  // (no hay manera)
    }
    if (tiempos.empty()) { v.error = nombre + ": it can't be watched, the file is damaged or incomplete"; return v; }
    const bool decimas = tramo < 15;
    std::string donde;
    for (size_t k = 0; k * (size_t) por < tiempos.size(); ++k) {
        const std::string f = fmt("lamina%zu.jpg", k);
        const size_t aqui = std::min((size_t) por, tiempos.size() - k * (size_t) por);
        std::string datos;
        const std::string cols = std::to_string(std::min<size_t>(aqui, (size_t) lado_rejilla)), filas = std::to_string((aqui + (size_t) lado_rejilla - 1) / (size_t) lado_rejilla);
        correr_con_tiempo({"ffmpeg", "-hide_banner", "-loglevel", "error", "-nostdin", "-framerate", "1", "-start_number", std::to_string(k * (size_t) por + 1), "-i", "f%02d.jpg",
                           "-vf", "tile=" + cols + "x" + filas + ":padding=6:color=white", "-frames:v", "1", "-q:v", "4", "-y", f}, dir, 60, salida);
        if (!leer_archivo(dir / f, datos)) continue;
        const std::string g = guardar_imagen(datos);
        if (g.empty()) continue;
        v.laminas.push_back(g);
        donde += "\nPicture " + std::to_string(v.laminas.size()) + ":";
        for (size_t i = 0; i < aqui; ++i) donde += (i ? " · " : " ") + minuto(tiempos[k * (size_t) por + i], decimas);
        v.fotogramas += (int) aqui;
    }
    if (v.laminas.empty()) { v.error = nombre + ": couldn't put its frames together"; return v; }
    const std::string largo = minuto(dura, dura < 10);
    v.texto = "🎬 Video «" + nombre + "» · " + largo + (v.ancho ? fmt(" · %dx%d", v.ancho, v.alto) : std::string()) + (v.sonido ? " · it has sound, which you can't hear" : "") +
              (tramo + 0.2 < dura ? " · only from " + minuto(desde, decimas) + " to " + minuto(hasta, decimas) : "") + "\nYou see it as " + std::to_string(v.fotogramas) +
              " frames in " + std::to_string(v.laminas.size()) + (v.laminas.size() == 1 ? " picture" : " pictures") +
              ". Each picture is a grid of frames in order: left to right, then the next row. The time of each frame:" + donde;
    v.resumen = "🎬 " + nombre + " (" + largo + ", " + std::to_string(v.fotogramas) + " frames)";
    v.ok = true;
    return v;
}

// Un vídeo que llega en los bytes de una petición (API).
inline bool video_de_bytes(const std::string & d, std::string & texto, std::vector<std::string> & imagenes) {
    if (!parece_video(d.substr(0, 1024)) && !gif_animado(d)) { texto = "[a video that couldn't be read: send it in base64 (data:video/mp4;base64,…)]"; return false; }
    std::error_code ec;
    fs::create_directories(carpeta(), ec);
    const fs::path f = carpeta() / id_aleatorio("subiendo-", 12);
    if (!escribir_archivo(f, d)) { texto = "[a video that couldn't be saved]"; return false; }
    const Video v = ver_video(f, "video");
    fs::remove(f, ec);
    texto = v.ok ? v.texto : "[a video that couldn't be watched: " + v.error + "]";
    imagenes.insert(imagenes.end(), v.laminas.begin(), v.laminas.end());
    return v.ok;
}
inline const bool kVideoPorApi = (g_video_de_bytes = &video_de_bytes, true);

// WebP, AVIF y TIFF → JPG (los motores locales no los leen todos).  "" si no se puede.
inline std::string a_jpg(const fs::path & p) {
    if (!hay_ffmpeg()) return "";
    std::error_code ec;
    fs::create_directories(carpeta(), ec);
    const std::string f = id_aleatorio("tmp-img-", 10) + ".jpg";
    std::string salida, datos;
    correr_con_tiempo({"ffmpeg", "-hide_banner", "-loglevel", "error", "-nostdin", "-protocol_whitelist", "file,crypto", "-i", ruta_txt(p), "-frames:v", "1", "-vf",
                       "scale=2048:2048:force_original_aspect_ratio=decrease:force_divisible_by=2", "-pix_fmt", "yuvj420p", "-q:v", "2", "-y", f}, carpeta(), 40, salida);
    leer_archivo(carpeta() / f, datos);
    fs::remove(carpeta() / f, ec);
    return mime(datos) == "image/jpeg" ? guardar_imagen(datos) : std::string();
}

}  // namespace cece::adjuntos
