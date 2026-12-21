// vista.hpp - 👓 La pantalla en texto, para cualquier modelo (también los que no ven imágenes, como el motor propio).
//
// Dos fuentes, en las coordenadas de la captura (las que usa el ratón):
//   · Elementos de la ventana de delante (botones, campos, enlaces, menús…) con su nombre, de la accesibilidad del
//     sistema: UI Automation en Windows, System Events en macOS.  (En Linux, de momento, solo el texto.)
//   · El texto que se lee en la pantalla (OCR): Windows.Media.Ocr en Windows, Vision en macOS y tesseract en Linux.
// Con eso, un modelo que no ve sabe qué hay y dónde pulsar: «[b3] botón «Guardar» (412, 88)».
#pragma once

#include "agentes.hpp"
#include "equipo.hpp"
#include "util.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <ole2.h>
#include <uiautomationclient.h>
#endif

namespace cece {
namespace vista {

struct Elemento {
    std::string tipo, nombre, valor;
    int x = 0, y = 0, ancho = 0, alto = 0;  // en coordenadas de la captura
    bool activo = true;
};
struct Linea {
    std::string texto;
    int x = 0, y = 0, ancho = 0, alto = 0;  // en coordenadas de la captura
};

inline std::string una_linea(std::string s, size_t max = 80) {
    for (char & c : s)
        if (c == '\n' || c == '\r' || c == '\t') c = ' ';
    std::string r;
    for (char c : s) if (!(c == ' ' && !r.empty() && r.back() == ' ')) r += c;
    return cortar(recortar(r), max);
}

// --------------------------------------------------------------------------------------------- elementos (accesibilidad)
#if defined(_WIN32)
namespace detalle {
inline std::string de_bstr(BSTR b) {
    if (!b) return "";
    const int n = SysStringLen(b);
    std::wstring w(b, (size_t) n);
    SysFreeString(b);
    return utf8_de(w);
}
inline const char * tipo_uia(int t) {
    switch (t) {
        case 50000: return "botón";
        case 50002: return "casilla";
        case 50003: return "desplegable";
        case 50004: return "campo";
        case 50005: return "enlace";
        case 50007: return "elemento";
        case 50011: return "menú";
        case 50013: return "opción";
        case 50015: return "deslizador";
        case 50019: return "pestaña";
        case 50024: return "rama";
        case 50029: return "fila";
        case 50030: return "documento";
        case 50031: return "botón";
        default: return nullptr;
    }
}
}  // namespace detalle

// Los de la ventana de delante (como mucho `max`).  En píxeles de pantalla: el proceso no tiene escalado de DPI, igual que
// el ratón y la captura.
inline std::vector<Elemento> elementos(std::string & err, size_t max = 150) {
    std::vector<Elemento> v;
    equipo::iniciar();
    const HRESULT ini = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    static const GUID kClsid = {0xff48dba4, 0x60ef, 0x4201, {0xaa, 0x87, 0x54, 0x10, 0x3e, 0xef, 0x59, 0x4e}};
    static const GUID kIid = {0x30cbe57d, 0xd9d0, 0x452a, {0xab, 0x13, 0x7a, 0xc5, 0xac, 0x48, 0x25, 0xee}};
    IUIAutomation * uia = nullptr;
    if (FAILED(CoCreateInstance(kClsid, nullptr, CLSCTX_INPROC_SERVER, kIid, (void **) &uia)) || !uia) {
        err = "UI Automation no está disponible";
        if (SUCCEEDED(ini)) CoUninitialize();
        return v;
    }
    HWND h = GetForegroundWindow();
    IUIAutomationElement * raiz = nullptr;
    if (!h || FAILED(uia->ElementFromHandle(h, &raiz)) || !raiz) {
        err = "no hay ninguna ventana delante";
    } else {
        // Solo los tipos que se pulsan o se rellenan, y sus propiedades de una vez (cada una por separado sería una
        // llamada a la otra app: lento con ventanas grandes, como un navegador).
        static const int kTipos[] = {50000, 50002, 50003, 50004, 50005, 50007, 50011, 50013, 50015, 50019, 50024, 50029, 50031};
        std::vector<IUIAutomationCondition *> conds;
        for (int t : kTipos) {
            VARIANT var;
            VariantInit(&var);
            var.vt = VT_I4;
            var.lVal = t;
            IUIAutomationCondition * c = nullptr;
            if (SUCCEEDED(uia->CreatePropertyCondition(UIA_ControlTypePropertyId, var, &c)) && c) conds.push_back(c);
        }
        IUIAutomationCondition * cond = nullptr;
        if (!conds.empty()) uia->CreateOrConditionFromNativeArray(conds.data(), (int) conds.size(), &cond);
        for (auto * c : conds) c->Release();
        IUIAutomationCacheRequest * cache = nullptr;
        if (cond && SUCCEEDED(uia->CreateCacheRequest(&cache)) && cache) {
            for (PROPERTYID pid : {UIA_ControlTypePropertyId, UIA_NamePropertyId, UIA_BoundingRectanglePropertyId, UIA_IsOffscreenPropertyId,
                                   UIA_IsEnabledPropertyId, UIA_IsPasswordPropertyId, UIA_ValueValuePropertyId})
                cache->AddProperty(pid);
            IUIAutomationElementArray * arr = nullptr;
            if (SUCCEEDED(raiz->FindAllBuildCache(TreeScope_Descendants, cond, cache, &arr)) && arr) {
                int n = 0;
                arr->get_Length(&n);
                for (int i = 0; i < n && v.size() < max; ++i) {
                    IUIAutomationElement * e = nullptr;
                    if (FAILED(arr->GetElement(i, &e)) || !e) continue;
                    CONTROLTYPEID t = 0;
                    BOOL fuera = FALSE, activo = TRUE, clave = FALSE;
                    RECT r{};
                    e->get_CachedControlType(&t);
                    e->get_CachedIsOffscreen(&fuera);
                    e->get_CachedIsEnabled(&activo);
                    e->get_CachedIsPassword(&clave);
                    e->get_CachedBoundingRectangle(&r);
                    const char * tipo = detalle::tipo_uia((int) t);
                    if (tipo && !fuera && r.right > r.left && r.bottom > r.top) {
                        BSTR b = nullptr;
                        e->get_CachedName(&b);
                        Elemento x;
                        x.tipo = tipo;
                        x.nombre = una_linea(detalle::de_bstr(b));
                        if (t == 50004 && !clave) {  // (el texto de un campo, si no es una contraseña)
                            VARIANT val;
                            VariantInit(&val);
                            if (SUCCEEDED(e->GetCachedPropertyValue(UIA_ValueValuePropertyId, &val)) && val.vt == VT_BSTR)
                                x.valor = una_linea(utf8_de(std::wstring(val.bstrVal, SysStringLen(val.bstrVal))), 60);
                            VariantClear(&val);
                        }
                        x.x = r.left;
                        x.y = r.top;
                        x.ancho = r.right - r.left;
                        x.alto = r.bottom - r.top;
                        x.activo = activo != FALSE;
                        if (!x.nombre.empty() || t == 50004) v.push_back(x);
                    }
                    e->Release();
                }
                arr->Release();
            }
            cache->Release();
        }
        if (cond) cond->Release();
        raiz->Release();
    }
    uia->Release();
    if (SUCCEEDED(ini)) CoUninitialize();
    // A coordenadas de la captura.
    for (auto & e : v) {
        int x2 = e.x + e.ancho, y2 = e.y + e.alto;
        equipo::a_captura(e.x, e.y);
        equipo::a_captura(x2, y2);
        e.ancho = x2 - e.x;
        e.alto = y2 - e.y;
    }
    return v;
}
#elif defined(__APPLE__)
// System Events (necesita el permiso de Accesibilidad, el mismo que el ratón).  En puntos, como el ratón.
inline std::vector<Elemento> elementos(std::string & err, size_t max = 150) {
    std::vector<Elemento> v;
    static const char * kJs = R"JS(
function run() {
  const se = Application('System Events');
  const p = se.processes.whose({frontmost: true})[0];
  const out = [];
  const roles = {AXButton:'botón', AXTextField:'campo', AXTextArea:'campo', AXLink:'enlace', AXCheckBox:'casilla',
                 AXRadioButton:'opción', AXMenuItem:'menú', AXPopUpButton:'desplegable', AXComboBox:'desplegable',
                 AXTab:'pestaña', AXRow:'fila', AXSlider:'deslizador', AXSearchField:'campo', AXMenuButton:'botón'};
  let w;
  try { w = p.windows[0]; w.name(); } catch (e) { return ''; }
  let todos = [];
  try { todos = w.entireContents(); } catch (e) { return ''; }
  for (let i = 0; i < todos.length && out.length < MAX; i++) {
    const e = todos[i];
    let r; try { r = e.role(); } catch (x) { continue; }
    if (!roles[r]) continue;
    let n = '';
    try { n = e.name() || ''; } catch (x) {}
    if (!n) try { n = e.description() || ''; } catch (x) {}
    if (!n) try { n = e.title() || ''; } catch (x) {}
    let val = '';
    if (r === 'AXTextField' || r === 'AXTextArea' || r === 'AXSearchField') try { val = String(e.value() || ''); } catch (x) {}
    let pos, tam;
    try { pos = e.position(); tam = e.size(); } catch (x) { continue; }
    if (!pos || !tam || tam[0] <= 0 || tam[1] <= 0) continue;
    if (!n && roles[r] !== 'campo') continue;
    out.push([roles[r], n, val, pos[0], pos[1], tam[0], tam[1]].join('\t').replace(/\n/g, ' '));
  }
  return out.join('\n');
})JS";
    std::string js = kJs;
    const size_t i = js.find("MAX");
    js.replace(i, 3, std::to_string(max));
    const fs::path f = fs::temp_directory_path() / ("cece-ui-" + id_aleatorio("", 6) + ".js");
    escribir_archivo(f, js);
    std::string out;
    const int rc = correr_con_tiempo({"osascript", "-l", "JavaScript", ruta_txt(f)}, fs::temp_directory_path(), 8, out, 400000);
    std::error_code ec;
    fs::remove(f, ec);
    if (rc != 0) { err = "System Events no respondió (¿permiso de Accesibilidad?)"; return v; }
    std::istringstream in(out);
    std::string l;
    while (std::getline(in, l)) {
        std::vector<std::string> c;
        std::string t;
        std::istringstream ls(l);
        while (std::getline(ls, t, '\t')) c.push_back(t);
        if (c.size() < 7) continue;
        Elemento e;
        e.tipo = c[0];
        e.nombre = una_linea(c[1]);
        e.valor = una_linea(c[2], 60);
        e.x = std::atoi(c[3].c_str());
        e.y = std::atoi(c[4].c_str());
        int x2 = e.x + std::atoi(c[5].c_str()), y2 = e.y + std::atoi(c[6].c_str());
        equipo::a_captura(e.x, e.y);
        equipo::a_captura(x2, y2);
        e.ancho = x2 - e.x;
        e.alto = y2 - e.y;
        v.push_back(e);
    }
    return v;
}
#else
inline std::vector<Elemento> elementos(std::string & err, size_t = 150) {
    err = "en Linux, la vista en texto es solo el texto de la pantalla";
    return {};
}
#endif

// --------------------------------------------------------------------------------------------- texto (OCR)
// Lee el texto de una imagen PNG (`ancho` x `alto` píxeles).  Las coordenadas, en píxeles de esa imagen.
// 📏 Para tesseract: quita los bordes de los botones y campos y los subrayados (líneas rectas finas).  Con ellos, a
// veces toma el botón entero por un dibujo y no lee su texto.  Una línea horizontal: 40 píxeles o más del mismo tono,
// de 1 a 3 de grueso (por encima y por debajo, otro tono en casi toda su longitud); se pinta con el fondo de encima.
// Una vertical solo si toca una horizontal quitada (la esquina de una caja): así no se borran las letras altas.
inline void quitar_lineas(std::vector<float> & g, int w, int h) {
    if (w < 64 || h < 16) return;
    auto G = [&](int x, int y) -> float & { return g[(size_t) y * w + x]; };
    std::vector<uint8_t> quitada((size_t) w * h, 0);
    std::vector<float> nuevo(g.size());
    const float kIgual = 10, kDistinto = 35;
    // ¿La fila/columna a distancia k es de otro tono en casi todo el tramo?
    auto distinta = [&](bool horiz, int fijo, int i0, int i1, int k) {
        const int f = fijo + k;
        if (f < 0 || f >= (horiz ? h : w)) return false;
        int dif = 0, n = 0;
        for (int i = i0; i < i1; ++i, ++n)
            if (std::fabs((horiz ? G(i, f) : G(f, i)) - (horiz ? G(i, fijo) : G(fijo, i))) > kDistinto) ++dif;
        return n > 0 && dif * 10 >= n * 9;
    };
    auto grosor = [&](bool horiz, int fijo, int i0, int i1, int & arriba) {
        int ku = 0, kd = 0;
        for (int k = 1; k <= 3 && !ku; ++k) if (distinta(horiz, fijo, i0, i1, -k)) ku = k;
        for (int k = 1; k <= 3 && !kd; ++k) if (distinta(horiz, fijo, i0, i1, k)) kd = k;
        arriba = ku;
        return ku && kd && ku + kd - 1 <= 3;
    };
    for (int pasada = 0; pasada < 2; ++pasada) {
        const bool horiz = pasada == 0;
        const int largo = horiz ? w : h, filas = horiz ? h : w;
        for (int f = 0; f < filas; ++f) {
            int i0 = 0;
            while (i0 < largo) {
                const float v0 = horiz ? G(i0, f) : G(f, i0);
                int i1 = i0 + 1;
                while (i1 < largo && std::fabs((horiz ? G(i1, f) : G(f, i1)) - v0) <= kIgual) ++i1;
                const int min_largo = horiz ? 40 : 10;
                int ku = 0;
                if (i1 - i0 >= min_largo && grosor(horiz, f, i0, i1, ku)) {
                    bool vale = horiz;
                    if (!horiz) {  // (vertical: solo si en un extremo hay una horizontal quitada, a 3 píxeles como mucho)
                        for (int d = -3; d <= 3 && !vale; ++d)
                            for (int e : {i0 - 1, i0, i0 + 1, i1 - 2, i1 - 1, i1}) {
                                const int x = f + d, y = e;
                                if (x >= 0 && x < w && y >= 0 && y < h && quitada[(size_t) y * w + x] == 1) { vale = true; break; }
                            }
                    }
                    if (vale)
                        for (int i = i0; i < i1; ++i) {
                            const int x = horiz ? i : f, y = horiz ? f : i;
                            const size_t q = (size_t) y * w + x;
                            if (quitada[q]) continue;
                            quitada[q] = (uint8_t) (horiz ? 1 : 2);
                            nuevo[q] = horiz ? G(x, f - ku) : G(f - ku, y);
                        }
                }
                i0 = i1;
            }
        }
    }
    for (size_t q = 0; q < g.size(); ++q)
        if (quitada[q]) g[q] = nuevo[q];
}

inline std::vector<Linea> ocr_png(const fs::path & png, std::string & err) {
    std::vector<Linea> v;
    std::string out;
#if defined(_WIN32)
    // Windows.Media.Ocr (viene con Windows 10/11; lee los idiomas que tengas instalados).  Con Windows PowerShell 5.1,
    // que sabe usar WinRT.
    static const char * kPs = R"PS(
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8
Add-Type -AssemblyName System.Runtime.WindowsRuntime
$null = [Windows.Storage.StorageFile, Windows.Storage, ContentType = WindowsRuntime]
$null = [Windows.Media.Ocr.OcrEngine, Windows.Foundation, ContentType = WindowsRuntime]
$null = [Windows.Graphics.Imaging.BitmapDecoder, Windows.Graphics, ContentType = WindowsRuntime]
$asTask = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' })[0]
function Esperar($op, [Type]$t) { $task = $asTask.MakeGenericMethod($t).Invoke($null, @($op)); $null = $task.Wait(-1); $task.Result }
$eng = [Windows.Media.Ocr.OcrEngine]::TryCreateFromUserProfileLanguages()
if ($null -eq $eng) { Write-Output 'SIN-IDIOMA'; exit 3 }
$f = Esperar ([Windows.Storage.StorageFile]::GetFileFromPathAsync($env:CECE_PNG)) ([Windows.Storage.StorageFile])
$s = Esperar ($f.OpenAsync([Windows.Storage.FileAccessMode]::Read)) ([Windows.Storage.Streams.IRandomAccessStream])
$d = Esperar ([Windows.Graphics.Imaging.BitmapDecoder]::CreateAsync($s)) ([Windows.Graphics.Imaging.BitmapDecoder])
$b = Esperar ($d.GetSoftwareBitmapAsync()) ([Windows.Graphics.Imaging.SoftwareBitmap])
$r = Esperar ($eng.RecognizeAsync($b)) ([Windows.Media.Ocr.OcrResult])
foreach ($l in $r.Lines) {
  $x1 = 1e9; $y1 = 1e9; $x2 = 0; $y2 = 0
  foreach ($w in $l.Words) { $q = $w.BoundingRect; $x1 = [Math]::Min($x1, $q.X); $y1 = [Math]::Min($y1, $q.Y); $x2 = [Math]::Max($x2, $q.X + $q.Width); $y2 = [Math]::Max($y2, $q.Y + $q.Height) }
  Write-Output ("{0}`t{1}`t{2}`t{3}`t{4}" -f [int]$x1, [int]$y1, [int]($x2 - $x1), [int]($y2 - $y1), $l.Text)
}
)PS";
    poner_entorno("CECE_PNG", ruta_txt(png));
    const fs::path f = fs::temp_directory_path() / ("cece-ocr-" + id_aleatorio("", 6) + ".ps1");
    escribir_archivo(f, std::string("\xEF\xBB\xBF") + kPs);  // (con BOM: Windows PowerShell 5.1 lo lee en UTF-8)
    const int rc = correr_con_tiempo({"powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", ruta_txt(f)},
                                     fs::temp_directory_path(), 30, out, 400000);
    std::error_code ec;
    fs::remove(f, ec);
    if (contiene(out, "SIN-IDIOMA")) { err = "Windows no tiene ningún idioma de OCR instalado (Configuración → Idioma)"; return v; }
    if (rc != 0) { err = "el OCR de Windows falló: " + cortar(recortar(out), 200); return v; }
#elif defined(__APPLE__)
    // Vision (el OCR de macOS), desde JavaScript para la automatización: sin compilar nada.
    static const char * kJs = R"JS(
ObjC.import('Vision'); ObjC.import('Foundation'); ObjC.import('AppKit');
function run(argv) {
  const url = $.NSURL.fileURLWithPath(argv[0]);
  const img = $.NSImage.alloc.initWithContentsOfURL(url);
  const rep = img.representations.objectAtIndex(0);
  const W = rep.pixelsWide, H = rep.pixelsHigh;
  const req = $.VNRecognizeTextRequest.alloc.init;
  req.recognitionLevel = 0;
  req.usesLanguageCorrection = true;
  const h = $.VNImageRequestHandler.alloc.initWithURLOptions(url, $({}));
  h.performRequestsError($([req]), null);
  const res = req.results, out = [];
  for (let i = 0; i < res.count; i++) {
    const o = res.objectAtIndex(i);
    const c = o.topCandidates(1);
    if (c.count < 1) continue;
    const t = c.objectAtIndex(0).string.js;
    const b = o.boundingBox;
    const x = b.origin.x * W, w = b.size.width * W, h2 = b.size.height * H, y = (1 - b.origin.y - b.size.height) * H;
    out.push([Math.round(x), Math.round(y), Math.round(w), Math.round(h2), t.replace(/[\t\n]/g, ' ')].join('\t'));
  }
  return out.join('\n');
})JS";
    const fs::path f = fs::temp_directory_path() / ("cece-ocr-" + id_aleatorio("", 6) + ".js");
    escribir_archivo(f, kJs);
    const int rc = correr_con_tiempo({"osascript", "-l", "JavaScript", ruta_txt(f), ruta_txt(png)}, fs::temp_directory_path(), 30, out, 400000);
    std::error_code ec;
    fs::remove(f, ec);
    if (rc != 0) { err = "el OCR de macOS falló: " + cortar(recortar(out), 200); return v; }
#else
    // tesseract (el instalador lo pone): palabras con su caja, que se juntan por líneas.  La letra de las apps es
    // pequeña para tesseract: la imagen va al doble (bilineal, en grises) si no es ya enorme, y las cajas se dividen después.
    std::string tsv;
    fs::path entrada = png;
    int k = 1;
    {
        std::string datos;
        equipo::Imagen a;
        if (leer_archivo(png, datos) && equipo::leer_imagen(std::vector<uint8_t>(datos.begin(), datos.end()), a) &&
            std::max(a.ancho, a.alto) <= 2200) {
            // (en grises: a tesseract le van mejor que los colores de los enlaces y botones)
            std::vector<float> gris((size_t) a.ancho * a.alto);
            for (size_t i = 0; i < gris.size(); ++i)
                gris[i] = 0.299f * a.rgb[i * 3] + 0.587f * a.rgb[i * 3 + 1] + 0.114f * a.rgb[i * 3 + 2];
            quitar_lineas(gris, a.ancho, a.alto);
            equipo::Imagen b;
            b.ancho = a.ancho * 2;
            b.alto = a.alto * 2;
            b.rgb.resize((size_t) b.ancho * b.alto * 3);
            for (int y = 0; y < b.alto; ++y) {
                const float fy = std::max(0.0f, (y + 0.5f) / 2 - 0.5f);
                const int y0 = std::min((int) fy, a.alto - 1), y1 = std::min(y0 + 1, a.alto - 1);
                const float ty = fy - (float) y0;
                for (int x = 0; x < b.ancho; ++x) {
                    const float fx = std::max(0.0f, (x + 0.5f) / 2 - 0.5f);
                    const int x0 = std::min((int) fx, a.ancho - 1), x1 = std::min(x0 + 1, a.ancho - 1);
                    const float tx = fx - (float) x0;
                    auto g = [&](int xx, int yy) { return gris[(size_t) yy * a.ancho + xx]; };
                    const float val = (g(x0, y0) * (1 - tx) + g(x1, y0) * tx) * (1 - ty) + (g(x0, y1) * (1 - tx) + g(x1, y1) * tx) * ty;
                    const uint8_t q = (uint8_t) std::lround(std::clamp(val, 0.0f, 255.0f));
                    uint8_t * d = &b.rgb[((size_t) y * b.ancho + x) * 3];
                    d[0] = d[1] = d[2] = q;
                }
            }
            const fs::path f2 = fs::temp_directory_path() / ("cece-ocr2-" + id_aleatorio("", 6) + ".png");
            const auto bytes = equipo::png(b);
            if (escribir_archivo(f2, std::string(bytes.begin(), bytes.end()))) {
                entrada = f2;
                k = 2;
            }
        }
    }
    const int rc_t = correr_con_tiempo({"tesseract", ruta_txt(entrada), "stdout", "-l", "spa+eng", "--psm", "3", "tsv"}, fs::temp_directory_path(),
                                       40, tsv, 2000000) == 0 ||
                             correr_con_tiempo({"tesseract", ruta_txt(entrada), "stdout", "--psm", "3", "tsv"}, fs::temp_directory_path(), 40, tsv,
                                               2000000) == 0
                         ? 0
                         : 1;
    if (k == 2) {
        std::error_code ec;
        fs::remove(entrada, ec);
    }
    if (rc_t != 0) {
        err = contiene(tsv, "not found") || tsv.empty() ? "falta tesseract (el OCR): instálalo (apt install tesseract-ocr tesseract-ocr-spa)"
                                                         : "tesseract falló: " + cortar(recortar(tsv), 200);
        return v;
    }
    // level page block par line word left top width height conf text
    std::istringstream in(tsv);
    std::string l;
    std::string clave_ant;
    while (std::getline(in, l)) {
        std::vector<std::string> c;
        std::string t;
        std::istringstream ls(l);
        while (std::getline(ls, t, '\t')) c.push_back(t);
        if (c.size() < 12 || c[0] != "5") continue;
        const std::string pal = recortar(c[11]);
        if (pal.empty() || std::atof(c[10].c_str()) < 30) continue;
        const std::string clave = c[2] + "." + c[3] + "." + c[4];
        const int x = std::atoi(c[6].c_str()) / k, y = std::atoi(c[7].c_str()) / k, w = std::atoi(c[8].c_str()) / k, h = std::atoi(c[9].c_str()) / k;
        if (clave != clave_ant || out.empty()) {
            out += (out.empty() ? "" : "\n") + std::to_string(x) + "\t" + std::to_string(y) + "\t" + std::to_string(w) + "\t" + std::to_string(h) + "\t" + pal;
            clave_ant = clave;
        } else {
            // (la misma línea: se alarga la caja)
            const size_t p = out.rfind('\n') == std::string::npos ? 0 : out.rfind('\n') + 1;
            std::istringstream ult(out.substr(p));
            int lx, ly, lw, lh;
            ult >> lx >> ly >> lw >> lh;
            std::string resto;
            std::getline(ult, resto);
            const int x2 = std::max(lx + lw, x + w), y1 = std::min(ly, y), y2 = std::max(ly + lh, y + h);
            out = out.substr(0, p) + std::to_string(lx) + "\t" + std::to_string(y1) + "\t" + std::to_string(x2 - lx) + "\t" +
                  std::to_string(y2 - y1) + "\t" + recortar(resto) + " " + pal;
        }
    }
#endif
    std::istringstream in2(out);
    std::string l2;
    while (std::getline(in2, l2)) {
        if (!l2.empty() && l2.back() == '\r') l2.pop_back();
        std::vector<std::string> c;
        size_t ini = 0;
        for (int k = 0; k < 4; ++k) {
            const size_t t = l2.find('\t', ini);
            if (t == std::string::npos) break;
            c.push_back(l2.substr(ini, t - ini));
            ini = t + 1;
        }
        if (c.size() < 4) continue;
        Linea x;
        x.x = std::atoi(c[0].c_str());
        x.y = std::atoi(c[1].c_str());
        x.ancho = std::atoi(c[2].c_str());
        x.alto = std::atoi(c[3].c_str());
        x.texto = una_linea(l2.substr(ini), 160);
        if (!x.texto.empty()) v.push_back(x);
    }
    return v;
}

// El texto de la pantalla ahora, en coordenadas de la captura.
inline std::vector<Linea> ocr_pantalla(std::string & err, int lado) {
    equipo::Imagen grande;
    if (!equipo::capturar(grande, err)) return {};
    equipo::escala_por_defecto(lado);
    // (como mucho 2560 de lado: el OCR de Windows no lee imágenes más grandes)
    const equipo::Imagen im = std::max(grande.ancho, grande.alto) > 2560 ? equipo::reducir(grande, 2560) : grande;
    const fs::path f = fs::temp_directory_path() / ("cece-pantalla-" + id_aleatorio("", 6) + ".png");
    {
        const auto p = equipo::png(im);
        std::ofstream o(f, std::ios::binary);
        o.write((const char *) p.data(), (std::streamsize) p.size());
    }
    std::vector<Linea> v = ocr_png(f, err);
    std::error_code ec;
    fs::remove(f, ec);
    const auto & e = equipo::estado();
    const double fx = e.cap_w > 0 ? (double) e.cap_w / im.ancho : 1.0, fy = e.cap_h > 0 ? (double) e.cap_h / im.alto : 1.0;
    for (auto & l : v) {
        l.x = (int) std::lround(l.x * fx);
        l.y = (int) std::lround(l.y * fy);
        l.ancho = (int) std::lround(l.ancho * fx);
        l.alto = (int) std::lround(l.alto * fy);
    }
    return v;
}

// Todo junto, para el modelo.  max_lineas: cuántas líneas de texto como mucho.
inline std::string en_texto(int lado, bool con_ocr = true, size_t max_lineas = 80, int max_elementos = 120) {
    std::string r, err_ui, err_ocr;
    const auto els = elementos(err_ui);
    if (!els.empty()) {
        r += "Elementos de la ventana de delante (pulsa en su centro):\n";
        int n = 0;
        for (const auto & e : els) {
            r += "- " + e.tipo + " «" + e.nombre + "»" + (e.valor.empty() ? "" : " = «" + e.valor + "»") + (e.activo ? "" : " (desactivado)") +
                 " (" + std::to_string(e.x + e.ancho / 2) + ", " + std::to_string(e.y + e.alto / 2) + ")\n";
            if (++n >= max_elementos) { r += "…\n"; break; }
        }
    }
    if (con_ocr) {
        auto ls = ocr_pantalla(err_ocr, lado);
        // (lo que ya dicen los elementos no se repite: menos tokens que leer)
        if (!els.empty()) {
            std::vector<std::string> nombres;
            for (const auto & e : els) nombres.push_back(minus(recortar(e.nombre)));
            ls.erase(std::remove_if(ls.begin(), ls.end(), [&](const Linea & l) {
                         const std::string t = minus(recortar(l.texto));
                         return t.size() < 2 || std::find(nombres.begin(), nombres.end(), t) != nombres.end();
                     }),
                     ls.end());
        }
        if (!ls.empty()) {
            r += "Texto en la pantalla (OCR, de arriba abajo):\n";
            std::vector<Linea> o = ls;
            std::stable_sort(o.begin(), o.end(), [](const Linea & a, const Linea & b) {
                return std::abs(a.y - b.y) > 6 ? a.y < b.y : a.x < b.x;
            });
            size_t n = 0;
            for (const auto & l : o) {
                r += "- «" + l.texto + "» (" + std::to_string(l.x + l.ancho / 2) + ", " + std::to_string(l.y + l.alto / 2) + ")\n";
                if (++n >= max_lineas) { r += "…\n"; break; }
            }
        } else if (!err_ocr.empty()) {
            r += "(sin OCR: " + err_ocr + ")\n";
        }
    }
    if (r.empty()) r = "(no he podido leer la pantalla" + (err_ui.empty() ? std::string() : ": " + err_ui) + ")\n";
    return r;
}

// La vista entre [Pantalla] y [/Pantalla]: el agente deja al modelo solo la última (las viejas ya no valen y gastan
// contexto: lo llenaban, el modelo olvidaba la tarea y repetía).
inline std::string marcada(const std::string & v) { return "[Pantalla]\n" + v + "[/Pantalla]\n"; }

}  // namespace vista
}  // namespace cece
