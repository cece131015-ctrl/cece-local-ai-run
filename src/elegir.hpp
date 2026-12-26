// elegir.hpp - 🎮 en qué gráficas y 💽 desde qué disco corre la IA: «cece gpu», «cece disk» y lo mismo en el panel.
//
// (Se incluye dentro de cece-local-ai-run.cpp, como servidor.hpp: usa su configuración y su catálogo.)
#pragma once

// ------------------------------------------------------------------ 🎮 gráficas
// Guarda qué gráficas usar.  Por su nombre y no por su número: un portátil con batería apaga la dedicada y los números cambian.
static bool guardar_gpus(const std::string & texto, const Equipo & e, std::string & err) {
    const EleccionGpu q = elegir_gpus(texto, e.vistas);
    const std::string t = minus(recortar(texto));
    std::string v;
    if (q.modo == EleccionGpu::NINGUNA) v = "none";
    else if (q.modo == EleccionGpu::ESTAS) {
        // (la que ahora no va también se puede elegir: se usará cuando vuelva)
        std::vector<std::string> luego;
        for (const std::string & x : q.faltan) {
            const auto p = elegir_paradas(x, e.paradas);
            if (p.empty()) { err = "I can't see «" + x + "»"; return false; }
            for (const GpuParada * y : p) luego.push_back(y->nombre);
        }
        if (q.faltan.empty() && (t == "both" || t == "las dos" || t == "las 2" || t == "ambas"))
            for (const GpuParada & p : e.paradas) if (p.avisar) luego.push_back(p.nombre);
        if (q.cuales.empty() && luego.empty()) { err = "I can't see any graphics card"; return false; }
        if (t == "all" || t == "todas" || t == "todos" || t == "*") v = "all";
        else {
            for (const std::string & n : luego) v += (v.empty() ? "" : ",") + n;
            for (const int i : q.cuales) v += (v.empty() ? "" : ",") + clave_gpu(e.vistas, (size_t) i);
        }
    }
    json c = cargar_config();
    if (!c.contains("opciones") || !c["opciones"].is_object()) c["opciones"] = json::object();
    json & op = c["opciones"];
    if (v.empty()) op.erase("gpu"); else op["gpu"] = v;
    if (q.modo != EleccionGpu::NINGUNA) {  // («solo CPU» puesto en otro ajuste mandaría sobre la gráfica que se acaba de elegir)
        op.erase("cpu");
        if (op.value("backend", std::string()) == "cpu") op.erase("backend");
    }
    guardar_config(c);
    return true;
}

static std::string nombres_gpus(const std::vector<Gpu> & v) {
    std::string r;
    for (const Gpu & g : v) r += (r.empty() ? "" : " + ") + nombre_gpu(g);
    return r.empty() ? "the CPU" : r;
}

// Lo que conviene saber de esa elección (para la terminal y el panel).
static std::vector<std::string> notas_gpus(const Equipo & e) {
    std::vector<std::string> r;
    const Gpu * dedicada = nullptr, * integrada = nullptr;
    for (const Gpu & g : e.gpus) (g.integrada ? integrada : dedicada) = &g;
    if (dedicada && integrada)
        r.push_back("The " + nombre_gpu(*integrada) + " has no memory of its own (it uses the RAM): it helps when the model doesn't fit in the " + nombre_gpu(*dedicada) +
                    ", and if it fits, the " + nombre_gpu(*dedicada) + " alone is usually faster.");
    if (e.gpus_a_mano && !e.gpus.empty() && magnitude_disponible())
        r.push_back("Cece Gigant Model Motor compiles itself for each new card or combination: the first time it can take up to 20 minutes.");
    return r;
}

static void imprimir_gpus(const Equipo & e, bool con_magnitude) {
    std::printf("\n%s🎮 Graphics cards%s\n\n", NEGRITA, RESET);
    const std::vector<GraficaMagnitude> mag = con_magnitude && magnitude_disponible() && !e.vistas.empty() ? graficas_magnitude() : std::vector<GraficaMagnitude>();
    if (e.vistas.empty()) std::printf("   None visible: the AI runs on the CPU.\n");
    for (const Gpu & g : e.vistas) {
        const bool usada = std::any_of(e.gpus.begin(), e.gpus.end(), [&](const Gpu & x) { return x.n == g.n; });
        std::string por, no;
        for (const auto & [b, n] : g.nombres) por += (por.empty() ? "" : ", ") + b;
        std::string m;
        if (!mag.empty()) m = selector_magnitude(e, g, mag, no).empty() ? " · Cece Gigant Model Motor can't use it (" + cortar(no, 90) + ")" : " · Cece Gigant Model Motor ✓";
        std::printf(" %s%s%s %s%d%s  %s%-34s%s %s%s · %s%s%s\n", VERDE, usada ? "▶" : " ", RESET, CIAN, g.n, RESET, usada ? NEGRITA : "", clave_gpu(e.vistas, (size_t) g.n).c_str(),
                    RESET, TENUE, g.integrada ? "uses the RAM" : (gb(g.total) + " of its own").c_str(), por.c_str(), m.c_str(), RESET);
    }
    for (const GpuParada & p : e.paradas) std::printf(" %s🚫 %s%s\n      %s%s%s\n", AMARILLO, p.nombre.c_str(), RESET, TENUE, p.por_que.c_str(), RESET);
}

// 🎮 cece gpu [0 | 1 | 0,1 | both | NOMBRE | auto | none]
static int cmd_gpu(const Args & a, Equipo & e) {
    std::string que;
    for (const auto & s : a.sueltos) que += (que.empty() ? "" : " ") + s;
    identificar_gpus(e);
    if (que.empty()) {
        imprimir_gpus(e, true);
        const bool varias = e.vistas.size() > 1;
        std::printf("\n   Now: %s%s%s%s\n", NEGRITA, nombres_gpus(e.gpus).c_str(), RESET, e.gpus_a_mano ? "" : " (automatic)");
        if (varias && consola_interactiva() && !a.tiene("--si")) {
            std::printf("   Which one? %sa number, «both», «auto», «none» (CPU only) or Enter to leave it:%s ", TENUE, RESET);
            std::fflush(stdout);
            if (!leer_linea(que)) return 0;
            que = recortar(que);
        } else {
            if (!e.vistas.empty())
                std::printf("\n   One: %scece gpu 0%s%s · automatic: %scece gpu auto%s · none (CPU only): %scece gpu none%s\n", CIAN, RESET,
                            varias ? (std::string(" · both: ") + CIAN + "cece gpu both" + RESET).c_str() : "", CIAN, RESET, CIAN, RESET);
        }
        if (que.empty()) return 0;
    }
    std::string err;
    if (!guardar_gpus(que, e, err)) {
        imprimir_gpus(e, false);
        std::printf("\n%s✗ %s.%s Write its number or part of its name: %scece gpu 0%s · %scece gpu both%s\n", ROJO, err.c_str(), RESET, CIAN, RESET, CIAN, RESET);
        return 1;
    }
    Args b;
    const json c = cargar_config();
    b.v["--gpu"] = c["opciones"].value("gpu", std::string());
    Equipo n = detectar_equipo(preferencias_gpu(b, false));
    if (!n.gpus_que_faltan.empty()) {
        std::printf("%s✓ Saved: %s%s\n", VERDE, b.str("--gpu").c_str(), RESET);
        avisar_gpus(n, false);
        return 0;
    }
    std::printf("%s✓ From now on the AI runs on: %s%s%s\n", VERDE, nombres_gpus(n.gpus).c_str(), n.gpus_a_mano ? "" : " (automatic)", RESET);
    for (const auto & x : notas_gpus(n)) std::printf("   %s%s%s\n", TENUE, x.c_str(), RESET);
    std::printf("   %sIt works with every engine (Cece Gigant Model Motor too). If the AI is open in another window, open it again.%s\n", TENUE, RESET);
    return 0;
}

// ------------------------------------------------------------------ 💽 discos
// Lo elegido («cece disk», el panel o --disk) → la carpeta de los modelos.  `escrito`: lo dice la orden, no los ajustes.
static bool aplicar_disco(const Args & a, bool escrito, std::string & err) {
    std::vector<fs::path> otras;
    const json c = cargar_config();
    if (c.contains("carpetas_modelos") && c["carpetas_modelos"].is_array())
        for (const auto & x : c["carpetas_modelos"]) if (x.is_string()) otras.push_back(ruta(x.get<std::string>()));
    const std::string v = recortar(a.str("--disco"));
    const std::string guardado = c.value("opciones", json::object()).value("disco", std::string());
    if (!guardado.empty()) otras.push_back(ruta(guardado));
    fs::path p;
    bool bien = true;
    if (!v.empty()) {
        if (!escrito && ruta(v).is_absolute()) p = ruta(v);
        else bien = elegir_disco(v, listar_discos(false), p, err) && (p.empty() || se_puede_escribir(p, err));
        if (!bien) p.clear();
    }
    poner_carpetas_modelos(p, otras);
    return bien;
}

// Apunta una carpeta donde hay modelos, para encontrarlos aunque se elija otra después.
static void recordar_carpeta(const fs::path & p) {
    json c = cargar_config();
    json l = json::array();
    std::vector<fs::path> ya = {carpeta_modelos_normal()};
    std::vector<fs::path> todas;
    if (c.contains("carpetas_modelos") && c["carpetas_modelos"].is_array())
        for (const auto & x : c["carpetas_modelos"]) if (x.is_string()) todas.push_back(ruta(x.get<std::string>()));
    todas.push_back(p);
    for (const auto & x : todas) {
        if (x.empty() || std::any_of(ya.begin(), ya.end(), [&](const fs::path & y) { return misma_ruta(x, y); })) continue;
        ya.push_back(x);
        l.push_back(ruta_txt(x));
    }
    if (l.empty()) c.erase("carpetas_modelos"); else c["carpetas_modelos"] = l;
    guardar_config(c);
    std::string err;
    Args a;
    a.v["--disco"] = c.value("opciones", json::object()).value("disco", std::string());
    aplicar_disco(a, false, err);
}

// Guarda el disco elegido («auto»: el de siempre) y crea su carpeta.
static bool guardar_disco(const std::string & texto, const std::vector<Disco> & discos, std::string & err) {
    fs::path p;
    if (!entorno("CECE_MODELOS").empty()) { err = "this computer has the CECE_MODELOS variable set, and it decides where the models live: remove it to choose the disk here"; return false; }
    if (!elegir_disco(texto, discos, p, err)) return false;
    if (!p.empty() && misma_ruta(p, carpeta_modelos_normal())) p.clear();
    if (!p.empty() && !se_puede_escribir(p, err)) {
#if !defined(_WIN32)
        err += ". Choose a folder of that disk that is yours: cece disk " + ruta_txt(p.parent_path().parent_path()) + "/FOLDER";
#endif
        return false;
    }
    const fs::path antes = carpeta_modelos();
    json c = cargar_config();
    if (!c.contains("opciones") || !c["opciones"].is_object()) c["opciones"] = json::object();
    if (p.empty()) c["opciones"].erase("disco"); else c["opciones"]["disco"] = ruta_txt(p);
    guardar_config(c);
    recordar_carpeta(antes);
    if (!p.empty()) recordar_carpeta(p);
    return true;
}

// Un modelo instalado y dónde está.
struct ModeloEnDisco {
    std::string id;
    fs::path archivo;
    uint64_t bytes = 0;
    bool falta = false;  // su disco no está conectado
};
static std::vector<ModeloEnDisco> modelos_y_discos() {
    std::vector<ModeloEnDisco> r;
    json cat = cargar_catalogo();
    if (adoptar_de_carpetas(cat)) guardar_catalogo(cat);
    std::error_code ec;
    for (const auto & m : cat["modelos"]) {
        if (!m.contains("instalado") || !m["instalado"].is_object()) continue;
        ModeloEnDisco x;
        x.id = m.value("id", "");
        x.archivo = ruta(m["instalado"].value("archivo", ""));
        x.bytes = m["instalado"].value("bytes", 0ULL);
        x.falta = !fs::exists(x.archivo, ec);
        r.push_back(x);
    }
    for (const auto & f : modelos_sueltos(cat)) {
        const InfoModelo m = leer_gguf(f);
        if (m.ok) r.push_back({nombre_suelto(f), f, m.bytes_total, false});
    }
    return r;
}

// ¿Está instalado, pero en un disco que ahora no está conectado?  El aviso, o vacío.
static std::string disco_que_falta(const std::string & nombre) {
    json cat = cargar_catalogo();
    const json * m = buscar_entrada(cat, nombre.empty() ? cargar_config().value("modelo", "") : nombre);
    if (!m || !m->contains("instalado") || !(*m)["instalado"].is_object()) return "";
    const fs::path f = ruta((*m)["instalado"].value("archivo", ""));
    std::error_code ec;
    if (f.empty() || fs::exists(f, ec)) return "";
    // (si falta también la carpeta de los modelos de ese disco, lo que falta es el disco; si no, es que se borró el archivo)
    std::vector<fs::path> conocidas;
    {
        CarpetasModelos & c = g_carpetas_modelos();
        std::lock_guard<std::mutex> l(c.mu);
        conocidas = c.otras;
        conocidas.push_back(c.elegida);
    }
    fs::path falta;
    for (const auto & k : conocidas) if (!k.empty() && !fs::is_directory(k, ec) && esta_dentro(f, k)) falta = k;
    if (falta.empty() && !fs::exists(f.root_path(), ec)) falta = f.root_path();  // («E:\», sin conectar)
    return falta.empty() ? "" : "«" + (*m).value("id", "") + "» is on a disk that isn't connected now (" + ruta_txt(falta) + ")";
}

struct Mudado {
    bool ya = false, copiado = false;  // ya estaba ahí · el original se queda (era tuyo, o con --keep)
    uint64_t bytes = 0;
    double segundos = 0;
    fs::path archivo;
    std::vector<fs::path> sin_borrar;
};

// 🚚 Lleva un modelo (con su visión, su cabeza MTP y su borrador) a otra carpeta de modelos.  Los de fuera de las carpetas de Cece son
// tuyos: se copian y el original se queda.
static bool mover_modelo(const std::string & nombre, const fs::path & destino, bool conservar, const std::function<void(double, double)> & cuenta,
                         const std::function<bool()> & seguir, Mudado & r, std::string & err) {
    fs::path archivo;
    std::string id;
    bool en_cat = false;
    if (!resolver_modelo(nombre, archivo, id, en_cat)) {
        err = disco_que_falta(nombre);
        if (err.empty()) err = "«" + nombre + "» isn't installed";
        return false;
    }
    const InfoModelo m = leer_gguf(archivo);
    if (!m.ok) { err = m.error; return false; }
    std::error_code ec;
    if (!se_puede_escribir(destino, err)) return false;
    const fs::path base = carpeta_modelos_de(archivo);
    if (!base.empty() && misma_ruta(base, destino)) { r.ya = true; r.archivo = archivo; return true; }

    // Qué archivos son.
    Mudanza mu;
    const fs::path rel = base.empty() ? fs::path() : fs::weakly_canonical(archivo, ec).lexically_relative(fs::weakly_canonical(base, ec));
    if (!base.empty() && std::distance(rel.begin(), rel.end()) > 1 && normalizar(ruta_txt(*rel.begin())) == normalizar(id))
        mu = mudanza_de_carpeta(base / *rel.begin(), destino / *rel.begin());  // Modelos/<id>/: toda la carpeta
    else {
        const fs::path de = archivo.parent_path(), a = base.empty() ? destino / ruta(id) : destino / rel.parent_path();
        std::set<fs::path> suyos(m.archivos.begin(), m.archivos.end()), extra;
        for (const fs::path & p : {m.mtp_aparte, m.mmproj, borrador::instalado(m)}) if (!p.empty() && misma_ruta(p.parent_path(), de)) extra.insert(p);
        bool hay_otros = false;  // (si en la carpeta hay más modelos, sus acompañantes pueden ser también de ellos: se copian)
        for (const auto & x : fs::directory_iterator(de, ec))
            hay_otros |= termina(minus(ruta_txt(x.path().filename())), ".gguf") && !es_acompanante(ruta_txt(x.path().filename())) &&
                         std::none_of(suyos.begin(), suyos.end(), [&](const fs::path & s) { return misma_ruta(s, x.path()); });
        for (const auto & p : suyos) mu.archivos.push_back({p, a / p.filename()});
        for (const auto & p : extra) { mu.archivos.push_back({p, a / p.filename()}); if (hay_otros) mu.dejar.insert(p); }
        for (const auto & [p, x] : mu.archivos) { std::error_code e; mu.bytes += (uint64_t) fs::file_size(p, e); }
        if (base.empty()) conservar = true;
        else if (!hay_otros) {  // (lo que deja Magnitude al lado, y la carpeta si queda vacía)
            for (const auto & x : fs::directory_iterator(de, ec)) if (es_de_trabajo(x.path())) mu.sobras.push_back(x.path());
            if (!misma_ruta(de, base)) mu.carpeta = de;
        }
    }
    if (mu.archivos.empty()) { err = "I can't find its files"; return false; }
    r.bytes = mu.bytes;
    r.copiado = conservar;
    fs::path nuevo;
    for (const auto & [de, a] : mu.archivos) if (misma_ruta(de, archivo)) nuevo = a;
    if (nuevo.empty()) { err = "I can't find its files"; return false; }
    r.archivo = nuevo;

    // En el catálogo, dónde está cada cosa.  (Lo de antes se mira ahora: después ya no estará.)
    std::map<std::string, std::string> claves;
    if (en_cat) {
        json cat = cargar_catalogo();
        if (const json * x = buscar_entrada(cat, id); x && x->contains("instalado"))
            for (const char * k : {"archivo", "mtp", "mmproj", "original"})
                if ((*x)["instalado"].contains(k) && (*x)["instalado"][k].is_string())
                    for (const auto & [de, a] : mu.archivos)
                        if (misma_ruta(de, ruta((*x)["instalado"][k].get<std::string>()))) claves[k] = ruta_txt(a);
    }
    const auto apuntar = [&]() -> bool {
        const InfoModelo n = leer_gguf(nuevo);
        if (!n.ok || n.bytes_total != m.bytes_total) return false;
        if (claves.empty()) return true;
        json cat = cargar_catalogo();
        json * x = buscar_entrada(cat, id);
        if (!x || !x->contains("instalado")) return false;
        for (const auto & [k, v] : claves) (*x)["instalado"][k] = v;
        return guardar_catalogo(cat);
    };
    const auto t0 = std::chrono::steady_clock::now();
    const auto fin = [&] { r.segundos = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };

    // En el mismo disco basta con cambiarlo de sitio.
    if (!conservar && mu.dejar.empty() && volumen_de(archivo) == volumen_de(destino)) {
        std::vector<std::pair<fs::path, fs::path>> hechos;
        bool bien = true;
        for (const auto & [de, a] : mu.archivos) {
            fs::create_directories(a.parent_path(), ec);
            ec.clear();
            if (fs::exists(a, ec)) { err = ruta_txt(a) + " already exists"; bien = false; break; }
            ec.clear();
            fs::rename(de, a, ec);
            if (ec) { err = "couldn't move " + ruta_txt(de.filename()) + ": is the model open? (" + ec.message() + ")"; bien = false; break; }
            hechos.push_back({de, a});
        }
        if (bien && !apuntar()) { err = "the moved model can't be opened"; bien = false; }
        if (!bien) {
            for (const auto & [de, a] : hechos) fs::rename(a, de, ec);
            return false;
        }
        limpiar_mudanza(mu);
        fin();
        return true;
    }
    const std::vector<Disco> discos = listar_discos(false);
    if (const Disco * d = disco_de(discos, destino); d && d->archivos_4gb)
        for (const auto & [de, a] : mu.archivos)
            if (fs::file_size(de, ec) >= 4294967295ull) {
                err = d->id + " is formatted as FAT32, where no file can be bigger than 4 GB, and this model has one of " + gb((uint64_t) fs::file_size(de, ec)) + ". Format it as exFAT or NTFS";
                return false;
            }
    uint64_t falta = 0;
    for (const auto & [de, a] : mu.archivos) if (!fs::exists(a, ec) || fs::file_size(a, ec) != fs::file_size(de, ec)) falta += (uint64_t) fs::file_size(de, ec);
    const uint64_t libre = disco_libre(destino);
    if (libre < falta + (1ull << 30)) { err = "it doesn't fit: it takes " + gb(falta) + " and there are " + gb(libre) + " free in " + ruta_txt(destino); return false; }
    const optimizar::Despierto no_dormir;
    const bool bien = hacer_mudanza(mu, conservar, cuenta, seguir, apuntar, r.sin_borrar, err);
    fin();
    return bien;
}

static void imprimir_discos(const std::vector<Disco> & discos, bool medir) {
    std::printf("\n%s💽 Disks%s %s(the AI reads each model from the disk where it is)%s\n\n", NEGRITA, RESET, TENUE, RESET);
    const auto modelos = modelos_y_discos();
    const fs::path ahora_en = carpeta_modelos();
    const Disco * elegido = disco_de(discos, ahora_en);
    for (size_t i = 0; i < discos.size(); ++i) {
        const Disco & d = discos[i];
        std::string aqui;
        for (const auto & m : modelos)
            if (!m.falta && disco_de(discos, m.archivo) == &d) aqui += (aqui.empty() ? "" : ", ") + m.id + " (" + gb(m.bytes) + ")";
        std::string v;
        if (medir) {
            std::string e2;
            const double x = medir_disco(d, modelos_en(d), e2);
            v = x > 0 ? fmt(" · reads at %.2f GB/s", x) : " · couldn't measure it" + (e2.empty() ? std::string() : " (" + e2 + ")");
        }
        std::printf(" %s%s%s %s%zu%s  %s%s%s%s  %s%s%s free of %s%s%s\n", VERDE, &d == elegido ? "▶" : " ", RESET, CIAN, i + 1, RESET, NEGRITA, d.id.c_str(), RESET,
                    d.nombre.empty() ? "" : (" " + d.nombre).c_str(), TENUE, d.tipo.empty() ? "" : (d.tipo + " · ").c_str(), gb(d.libre).c_str(), gb(d.total).c_str(),
                    v.c_str(), RESET);
        if (!aqui.empty()) std::printf("       %smodels here: %s%s\n", TENUE, aqui.c_str(), RESET);
    }
    for (const auto & m : modelos)
        if (m.falta) std::printf("   %s⏏ %s: %s (%s)%s\n", AMARILLO, m.id.c_str(), disco_que_falta(m.id).empty() ? "its file isn't there any more" : "its disk isn't connected", ruta_txt(m.archivo).c_str(), RESET);
    std::printf("\n   New models go to %s%s%s\n", NEGRITA, ruta_txt(ahora_en).c_str(), RESET);
    if (const fs::path f = carpeta_modelos_que_falta(); !f.empty())
        std::printf("   %s⚠ The disk you chose isn't connected now (%s).%s\n", AMARILLO, ruta_txt(f).c_str(), RESET);
}

static int mudar_y_contar(const std::string & nombre, const fs::path & destino, bool conservar) {
    std::printf("🚚 %s%s%s → %s\n", NEGRITA, nombre.c_str(), RESET, ruta_txt(destino).c_str());
    std::fflush(stdout);
    Mudado r;
    std::string err;
    g_parar = false;
    g_generando = true;  // (Ctrl+C para la copia y lo deja todo como estaba)
    instalar_ctrl_c();
    bool pintado = false;
    const bool bien = mover_modelo(nombre, destino, conservar, [&](double pct, double gbs) {
        if (!g_color && !g_barra) return;
        std::printf("\r   %5.1f %%%s        ", pct, gbs > 0 ? fmt(" · %.2f GB/s", gbs).c_str() : "");
        std::fflush(stdout);
        pintado = true;
    }, [] { return !hay_que_parar(); }, r, err);
    g_generando = false;
    if (pintado) std::printf("\n");
    if (!bien) { std::printf("%s✗ %s%s\n", ROJO, err.c_str(), RESET); return 1; }
    if (r.ya) { std::printf("   %s✓ It was already there.%s\n", VERDE, RESET); return 0; }
    std::printf("   %s✓ %s %s in %s%s\n", VERDE, r.copiado ? "Copied" : "Moved", gb(r.bytes).c_str(),
                r.segundos >= 90 ? fmt("%.1f min", r.segundos / 60).c_str() : fmt("%.0f s", std::ceil(r.segundos)).c_str(), RESET);
    if (r.copiado) std::printf("   %sThe original stays where it was; the AI uses the new one.%s\n", TENUE, RESET);
    if (!r.sin_borrar.empty())
        std::printf("   %s⚠ The old copy couldn't be deleted (is the model open?): delete it when you close it: %s%s\n", AMARILLO, ruta_txt(r.sin_borrar[0]).c_str(), RESET);
    recordar_carpeta(destino);
    return 0;
}

// 💽 cece disk [D: | número | carpeta | auto] [--measure]   ·   cece disk move MODELO|all [D:] [--keep]
static int cmd_disco(const Args & a) {
    const std::vector<Disco> discos = listar_discos();
    std::vector<std::string> s = a.sueltos;
    std::string err;
    if (!s.empty() && (minus(s[0]) == "move" || minus(s[0]) == "mover" || minus(s[0]) == "mueve")) {
        if (s.size() < 2) { std::printf("Usage: cece disk move <model|all> [%s] [--keep]\n", discos.size() > 1 ? discos[1].id.c_str() : "D:"); return 1; }
        fs::path destino = carpeta_modelos();
        if (s.size() > 2) {
            std::string t;
            for (size_t i = 2; i < s.size(); ++i) t += (t.empty() ? "" : " ") + s[i];
            if (!elegir_disco(t, discos, destino, err)) { std::printf("%s✗ %s.%s See them with: %scece disk%s\n", ROJO, err.c_str(), RESET, CIAN, RESET); return 1; }
            if (destino.empty()) destino = carpeta_modelos_normal();
        }
        if (const std::string q = minus(s[1]); q == "all" || q == "todo" || q == "todos") {
            int rc = 0;
            for (const auto & m : modelos_y_discos())
                if (!m.falta && !carpeta_modelos_de(m.archivo).empty() && !esta_dentro(m.archivo, destino)) { rc |= mudar_y_contar(m.id, destino, a.tiene("--conservar")); if (hay_que_parar()) break; }
            return rc;
        }
        return mudar_y_contar(s[1], destino, a.tiene("--conservar"));
    }
    std::string que;
    for (const auto & x : s) que += (que.empty() ? "" : " ") + x;
    if (que.empty()) {
        imprimir_discos(discos, a.tiene("--medir"));
        if (discos.size() < 2) {
            std::printf("\n   %sThis computer has only one disk. When you connect another one (an SSD in USB also works), it shows up here.%s\n", TENUE, RESET);
            return 0;
        }
        if (consola_interactiva() && !a.tiene("--medir")) {
            std::printf("   Which disk should the AI run from? %sa number, or Enter to leave it:%s ", TENUE, RESET);
            std::fflush(stdout);
            if (!leer_linea(que)) return 0;
            que = recortar(que);
        } else
            std::printf("\n   Choose: %scece disk %s%s · move a model: %scece disk move MODEL %s%s · how fast they are: %scece disk --measure%s\n", CIAN, discos[1].id.c_str(), RESET, CIAN,
                        discos[1].id.c_str(), RESET, CIAN, RESET);
        if (que.empty()) return 0;
    }
    if (!guardar_disco(que, discos, err)) { std::printf("%s✗ %s.%s See them with: %scece disk%s\n", ROJO, err.c_str(), RESET, CIAN, RESET); return 1; }
    const fs::path destino = carpeta_modelos();
    std::printf("%s✓ From now on the models go to %s%s\n", VERDE, ruta_txt(destino).c_str(), RESET);
    if (const Disco * d = disco_de(discos, destino)) {
        if (d->lento)
            std::printf("   %s⚠ It's a slow disk (%s): a model that doesn't fit in the graphics card and the RAM is read from it while it writes. An SSD is much faster.%s\n", AMARILLO,
                        d->tipo.c_str(), RESET);
        if (d->archivos_4gb) std::printf("   %s⚠ It's formatted as FAT32: files bigger than 4 GB don't fit in it (most models). Format it as exFAT or NTFS.%s\n", AMARILLO, RESET);
    }
    // Los que ya hay siguen corriendo desde donde están: llevarlos es lo que cambia de disco a la IA.
    std::vector<ModeloEnDisco> fuera;
    std::string lista;
    uint64_t total = 0;
    for (const auto & m : modelos_y_discos())
        if (!m.falta && !carpeta_modelos_de(m.archivo).empty() && !esta_dentro(m.archivo, destino)) {
            fuera.push_back(m);
            total += m.bytes;
            lista += (lista.empty() ? "" : ", ") + m.id + " (" + gb(m.bytes) + ")";
        }
    if (fuera.empty()) return 0;
    std::printf("   Still on another disk (and they run from there): %s\n", lista.c_str());
    if (!consola_interactiva() && !a.tiene("--si")) {
        std::printf("   Move them: %scece disk move all%s\n", CIAN, RESET);
        return 0;
    }
    if (!preguntar(fmt("   Move them now, so they run from the new one? (%s)", gb(total).c_str()), a)) return 0;
    int rc = 0;
    for (const auto & m : fuera) { rc |= mudar_y_contar(m.id, destino, false); if (hay_que_parar()) break; }
    return rc;
}

// --disk en una orden que abre un modelo: si el modelo está en otro disco, ofrece llevarlo.  true: se ha movido.
static bool ofrecer_mudanza(const Args & a, const std::string & nombre) {
    if (!a.tiene("--dicho-disco")) return false;
    fs::path archivo;
    std::string id;
    bool en_cat = false;
    if (!resolver_modelo(nombre, archivo, id, en_cat)) return false;
    const fs::path destino = carpeta_modelos();
    if (esta_dentro(archivo, destino)) return false;
    const uint64_t pesa = leer_gguf(archivo).bytes_total;
    // (sin nadie delante no se pregunta: se comería la primera línea de lo que le llega)
    if ((consola_interactiva() || a.tiene("--si")) && preguntar(fmt("💽 %s is in %s. Move it to %s, so it runs from there? (%s)", id.c_str(), ruta_txt(archivo.parent_path()).c_str(), ruta_txt(destino).c_str(), gb(pesa).c_str()), a))
        return mudar_y_contar(nombre, destino, false) == 0;
    std::printf("%s💽 %s runs from the disk where it is (%s). To move it: cece disk move %s%s\n", TENUE, id.c_str(), ruta_txt(archivo.parent_path()).c_str(), id.c_str(), RESET);
    return false;
}
