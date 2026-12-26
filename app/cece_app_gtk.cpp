// cece_app_gtk.cpp - 🐧 Cece: la app de Linux.  Una ventana con el panel (chat, modelos, agentes, descargas...) sin
// navegador: arranca el motor (cece-local-ai-run servir) en segundo plano, espera a que esté listo y lo enseña con
// WebKitGTK.  Al cerrar, para el motor de forma ordenada (guarda el contexto en el disco).  Como la de Windows.
//
//   cece-app                 abre la ventana (si ya estaba abierta, la trae delante)
//   cece-app --puerto 8081   en otro puerto
//
// Si ya hay un «cece servir» en el 8080 (de una terminal, por ejemplo), se usa ese y no se arranca otro.
#include "app_posix.hpp"

#include <gtk/gtk.h>
#include <glib-unix.h>
#include <webkit2/webkit2.h>

namespace {

using namespace cece_app;

struct App {
    GtkApplication * gapp = nullptr;
    GtkWidget * ventana = nullptr;
    WebKitWebView * web = nullptr;
    Motor motor;
    UnaSola una;
    std::thread hilo;
    std::atomic<bool> cancelar{false};
    int puerto_pedido = 0;
    bool listo = false, saliendo = false;
    guint vigilante = 0;

    std::string url() const { return "http://127.0.0.1:" + std::to_string(motor.puerto) + "/"; }

    void ensenar(const std::string & html) {
        if (web) webkit_web_view_load_html(web, html.c_str(), "about:blank");
    }

    // --- el motor, en otro hilo (la ventana sigue viva mientras arranca)
    // («callado»: el motor se cerró de golpe y se abre otra vez en el mismo sitio, sin quitar el panel: la página espera y sigue sola)
    void arrancar_motor(bool callado = false) {
        if (hilo.joinable()) hilo.join();
        if (motor.propio && motor.vivo()) motor.parar();  // (reintentar: el que no respondió, fuera)
        listo = false;
        cancelar = false;
        if (!callado) ensenar(pagina_arranque());
        sigue = callado;
        const int r = motor.lanzar(callado ? motor.puerto : puerto_pedido);  // (aquí, en el hilo principal)
        hilo = std::thread([this, r] {
            const bool ok = r == 1 || (r == 0 && motor.esperar(cancelar));
            g_idle_add(
                [](gpointer p) -> gboolean {
                    auto * a = static_cast<std::pair<App *, bool> *>(p);
                    a->first->motor_listo(a->second);
                    delete a;
                    return G_SOURCE_REMOVE;
                },
                new std::pair<App *, bool>(this, ok));
        });
    }
    void motor_listo(bool ok) {
        if (saliendo) return;
        listo = ok;
        if (ok && sigue) {}
        else if (ok) webkit_web_view_load_uri(web, url().c_str());
        else ensenar(pagina_error(motor));
        std::printf("%s\n", ok ? ("Cece: the engine answers at " + url()).c_str() : ("Cece: " + motor.error).c_str());
        std::fflush(stdout);
    }
    // Cada 3 s: si el motor que arrancó la app se cerró de golpe, lo abre otra vez; si se cierra siempre, lo dice (con su registro).
    bool sigue = false;
    Reabrir reabrir;
    static gboolean vigilar(gpointer p) {
        auto * a = static_cast<App *>(p);
        if (a->listo && a->motor.propio && !a->motor.vivo()) {
            a->listo = false;
            const bool otra = a->motor.de_golpe() && a->reabrir.toca();
            a->motor.anotar_cierre(otra);
            if (otra) { a->arrancar_motor(true); return G_SOURCE_CONTINUE; }
            a->motor.error = "the engine has closed";
            a->ensenar(pagina_error(a->motor));
        }
        return G_SOURCE_CONTINUE;
    }

    // --- cerrar: guarda dónde estaba la ventana, para el motor de forma ordenada y sale
    void salir() {
        if (saliendo) return;
        saliendo = true;
        cancelar = true;
        if (ventana) {
            int x = 0, y = 0, w = 0, h = 0;
            gtk_window_get_position(GTK_WINDOW(ventana), &x, &y);
            gtk_window_get_size(GTK_WINDOW(ventana), &w, &h);
            if (!gtk_window_is_maximized(GTK_WINDOW(ventana))) guardar_ventana(x, y, w, h);
            gtk_widget_hide(ventana);
        }
        while (g_main_context_iteration(nullptr, FALSE)) {}
        if (hilo.joinable()) hilo.join();
        motor.parar();
        std::printf("Cece: parado\n");
        std::fflush(stdout);
        g_application_quit(G_APPLICATION(gapp));
    }

    // --- lo que se pulsa en sus páginas (cece:…) y los enlaces de fuera (al navegador)
    static gboolean decidir(WebKitWebView *, WebKitPolicyDecision * d, WebKitPolicyDecisionType tipo, gpointer p) {
        auto * a = static_cast<App *>(p);
        if (tipo != WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION && tipo != WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION) return FALSE;
        WebKitNavigationAction * acc = webkit_navigation_policy_decision_get_navigation_action(WEBKIT_NAVIGATION_POLICY_DECISION(d));
        const char * u = webkit_uri_request_get_uri(webkit_navigation_action_get_request(acc));
        const std::string url = u ? u : "";
        if (url.rfind("cece:", 0) == 0) {
            webkit_policy_decision_ignore(d);
            if (url == "cece:reiniciar") a->arrancar_motor();
            else if (url == "cece:registro") g_app_info_launch_default_for_uri(("file://" + a->motor.registro).c_str(), nullptr, nullptr);
            return TRUE;
        }
        if (!es_del_panel(url, a->motor.puerto) || tipo == WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION) {
            webkit_policy_decision_ignore(d);
            g_app_info_launch_default_for_uri(url.c_str(), nullptr, nullptr);
            return TRUE;
        }
        return FALSE;
    }

    void activar() {
        if (ventana) {  // (otra vez: la de siempre, delante)
            gtk_window_present(GTK_WINDOW(ventana));
            return;
        }
        ventana = gtk_application_window_new(gapp);
        gtk_window_set_title(GTK_WINDOW(ventana), "Cece");
        int x = 0, y = 0, w = 1280, h = 860;
        const bool guardada = leer_ventana(x, y, w, h);
        gtk_window_set_default_size(GTK_WINDOW(ventana), w, h);
        if (guardada) gtk_window_move(GTK_WINDOW(ventana), x, y);
        const std::string icono = carpeta_programa() + "/cece-icono.png";
        if (existe(icono)) gtk_window_set_icon_from_file(GTK_WINDOW(ventana), icono.c_str(), nullptr);
        // Sus datos (cookies, almacenamiento del panel) en <datos>/app/webview.
        const std::string d = carpeta_datos() + "/app/webview";
        crear_carpetas(d);
        WebKitWebsiteDataManager * dm = webkit_website_data_manager_new("base-data-directory", d.c_str(), "base-cache-directory",
                                                                        (d + "/cache").c_str(), nullptr);
        WebKitWebContext * ctx = webkit_web_context_new_with_website_data_manager(dm);
        web = WEBKIT_WEB_VIEW(g_object_new(WEBKIT_TYPE_WEB_VIEW, "web-context", ctx, nullptr));
        g_object_unref(dm);
        WebKitSettings * s = webkit_web_view_get_settings(web);
        webkit_settings_set_enable_developer_extras(s, getenv("CECE_APP_DEPURAR") != nullptr);
        webkit_settings_set_javascript_can_access_clipboard(s, TRUE);
        webkit_settings_set_enable_media_stream(s, TRUE);  // 🎤 el micrófono, cuando lo enciendes en el panel
        g_signal_connect(web, "permission-request", G_CALLBACK(+[](WebKitWebView * w, WebKitPermissionRequest * q, gpointer) -> gboolean {
                             const char * u = webkit_web_view_get_uri(w);
                             if (!u || std::string(u).rfind("http://127.0.0.1:", 0) != 0 || !WEBKIT_IS_USER_MEDIA_PERMISSION_REQUEST(q)) return FALSE;
                             if (webkit_user_media_permission_is_for_video_device(WEBKIT_USER_MEDIA_PERMISSION_REQUEST(q))) return FALSE;
                             webkit_permission_request_allow(q);
                             return TRUE;
                         }), nullptr);
        // 🎮 El panel, con la CPU: la memoria de la gráfica queda para el modelo.
        webkit_settings_set_hardware_acceleration_policy(s, WEBKIT_HARDWARE_ACCELERATION_POLICY_NEVER);
        GdkRGBA fondo{15 / 255.0, 17 / 255.0, 23 / 255.0, 1.0};
        webkit_web_view_set_background_color(web, &fondo);
        g_signal_connect(web, "decide-policy", G_CALLBACK(decidir), this);
        gtk_container_add(GTK_CONTAINER(ventana), GTK_WIDGET(web));
        g_signal_connect(ventana, "delete-event", G_CALLBACK(+[](GtkWidget *, GdkEvent *, gpointer p) -> gboolean {
                             static_cast<App *>(p)->salir();
                             return TRUE;
                         }),
                         this);
        gtk_widget_show_all(ventana);
        vigilante = g_timeout_add(3000, vigilar, this);
        arrancar_motor();
    }
};

App * g_app = nullptr;

}  // namespace

int main(int argc, char ** argv) {
    // (en Wayland y X11; sin aceleración si la gráfica da guerra: CECE_APP_SIN_GPU=1)
    if (getenv("CECE_APP_SIN_GPU")) setenv("WEBKIT_DISABLE_COMPOSITING_MODE", "1", 1);
    App app;
    g_app = &app;
    app.puerto_pedido = puerto_de_args(argc, argv);
    if (!app.una.tomar()) {
        std::printf("Cece is already open: bringing it to the front.\n");
        return 0;
    }
    app.gapp = gtk_application_new("io.github.cece131015.Cece", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app.gapp, "activate", G_CALLBACK(+[](GtkApplication *, gpointer p) { static_cast<App *>(p)->activar(); }), &app);
    app.una.escuchar([] {
        g_idle_add([](gpointer) -> gboolean {
            if (g_app && g_app->ventana) gtk_window_present(GTK_WINDOW(g_app->ventana));
            return G_SOURCE_REMOVE;
        }, nullptr);
    });
    // Ctrl+C o «kill»: como cerrar la ventana (el motor para de forma ordenada).
    for (int sig : {SIGINT, SIGTERM, SIGHUP})
        g_unix_signal_add(sig, [](gpointer) -> gboolean {
            if (g_app) g_app->salir();
            return G_SOURCE_REMOVE;
        }, nullptr);
    // (gtk no debe ver --puerto)
    char * solo[] = {argv[0], nullptr};
    const int r = g_application_run(G_APPLICATION(app.gapp), 1, solo);
    if (!app.saliendo) { app.cancelar = true; if (app.hilo.joinable()) app.hilo.join(); app.motor.parar(); }
    if (app.hilo.joinable()) app.hilo.join();
    g_object_unref(app.gapp);
    g_app = nullptr;
    return r;
}
