// cece_app_mac.mm - 🍎 Cece: la app de macOS.  Una ventana con el panel (chat, modelos, agentes, descargas...) sin
// navegador: arranca el motor (cece-local-ai-run servir) en segundo plano, espera a que esté listo y lo enseña con
// WKWebView (el WebKit de Safari).  Al cerrar, para el motor de forma ordenada (guarda el contexto en el disco).
// El instalador la deja en ~/Applications/Cece.app.  Como la de Windows y la de Linux.
//
//   cece-app                 abre la ventana (si ya estaba abierta, la trae delante)
//   cece-app --puerto 8081   en otro puerto
#include "app_posix.hpp"

#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>

using namespace cece_app;

static NSString * NS(const std::string & s) { return [NSString stringWithUTF8String:s.c_str()] ?: @""; }

@interface CeceApp : NSObject <NSApplicationDelegate, NSWindowDelegate, WKNavigationDelegate, WKUIDelegate>
@property(strong) NSWindow * ventana;
@property(strong) WKWebView * web;
@end

@implementation CeceApp {
    Motor _motor;
    UnaSola _una;
    std::thread _hilo;
    std::atomic<bool> _cancelar;
    int _puerto;
    BOOL _listo, _saliendo, _sigue;
    Reabrir _reabrir;
    NSTimer * _vigilante;
    dispatch_source_t _senales[3];
}

- (instancetype)initConPuerto:(int)puerto {
    if ((self = [super init])) {
        _puerto = puerto;
        _cancelar = false;
    }
    return self;
}

- (BOOL)tomar {
    if (!_una.tomar()) return NO;
    __weak CeceApp * yo = self;
    _una.escuchar([yo] {
        dispatch_async(dispatch_get_main_queue(), ^{
          [NSApp activateIgnoringOtherApps:YES];
          [yo.ventana makeKeyAndOrderFront:nil];
        });
    });
    return YES;
}

- (std::string)url {
    return "http://127.0.0.1:" + std::to_string(_motor.puerto) + "/";
}

- (void)ensenar:(const std::string &)html {
    [self.web loadHTMLString:NS(html) baseURL:nil];
}

// --- el menú (sin él no van Cmd+C, Cmd+V ni Cmd+Q)
- (void)prepararMenu {
    NSMenu * barra = [NSMenu new];
    NSMenuItem * app = [NSMenuItem new];
    [barra addItem:app];
    NSMenu * m = [[NSMenu alloc] initWithTitle:@"Cece"];
    [m addItemWithTitle:@"About Cece" action:@selector(orderFrontStandardAboutPanel:) keyEquivalent:@""];
    [m addItem:[NSMenuItem separatorItem]];
    [m addItemWithTitle:@"Open in the browser" action:@selector(abrirNavegador:) keyEquivalent:@"b"];
    [m addItemWithTitle:@"Models folder" action:@selector(abrirModelos:) keyEquivalent:@""];
    [m addItemWithTitle:@"Engine log" action:@selector(abrirRegistro:) keyEquivalent:@""];
    [m addItemWithTitle:@"Restart the engine" action:@selector(reiniciar:) keyEquivalent:@"r"];
    [m addItem:[NSMenuItem separatorItem]];
    [m addItemWithTitle:@"Ocultar Cece" action:@selector(hide:) keyEquivalent:@"h"];
    [m addItemWithTitle:@"Quit Cece" action:@selector(terminate:) keyEquivalent:@"q"];
    for (NSMenuItem * i in m.itemArray)
        if (i.action == @selector(abrirNavegador:) || i.action == @selector(abrirModelos:) || i.action == @selector(abrirRegistro:) ||
            i.action == @selector(reiniciar:))
            i.target = self;
    app.submenu = m;
    NSMenuItem * ed = [NSMenuItem new];
    [barra addItem:ed];
    NSMenu * e = [[NSMenu alloc] initWithTitle:@"Edición"];
    [e addItemWithTitle:@"Deshacer" action:@selector(undo:) keyEquivalent:@"z"];
    [e addItemWithTitle:@"Rehacer" action:@selector(redo:) keyEquivalent:@"Z"];
    [e addItem:[NSMenuItem separatorItem]];
    [e addItemWithTitle:@"Cortar" action:@selector(cut:) keyEquivalent:@"x"];
    [e addItemWithTitle:@"Copiar" action:@selector(copy:) keyEquivalent:@"c"];
    [e addItemWithTitle:@"Pegar" action:@selector(paste:) keyEquivalent:@"v"];
    [e addItemWithTitle:@"Select all" action:@selector(selectAll:) keyEquivalent:@"a"];
    ed.submenu = e;
    NSMenuItem * ve = [NSMenuItem new];
    [barra addItem:ve];
    NSMenu * w = [[NSMenu alloc] initWithTitle:@"Ventana"];
    [w addItemWithTitle:@"Minimizar" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    [w addItemWithTitle:@"Cerrar" action:@selector(performClose:) keyEquivalent:@"w"];
    ve.submenu = w;
    NSApp.mainMenu = barra;
    NSApp.windowsMenu = w;
}

- (void)abrirNavegador:(id)s {
    [[NSWorkspace sharedWorkspace] openURL:[NSURL URLWithString:NS([self url])]];
}
- (void)abrirModelos:(id)s {
    const std::string d = carpeta_datos() + "/Modelos";
    crear_carpetas(d);
    [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:NS(d)]];
}
- (void)abrirRegistro:(id)s {
    if (!_motor.registro.empty()) [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:NS(_motor.registro)]];
}
- (void)reiniciar:(id)s {
    [self arrancarMotor];
}

// --- el motor, en otro hilo (la ventana sigue viva mientras arranca)
- (void)arrancarMotor {
    [self arrancarMotorCallado:NO];
}
// («callado»: el motor se cerró de golpe y se abre otra vez en el mismo sitio, sin quitar el panel: la página espera y sigue sola)
- (void)arrancarMotorCallado:(BOOL)callado {
    if (_hilo.joinable()) _hilo.join();
    if (_motor.propio && _motor.vivo()) _motor.parar();
    _listo = NO;
    _cancelar = false;
    if (!callado) [self ensenar:pagina_arranque()];
    _sigue = callado;
    const int r = _motor.lanzar(callado ? _motor.puerto : _puerto);
    __weak CeceApp * yo = self;
    Motor * m = &_motor;
    std::atomic<bool> * c = &_cancelar;
    _hilo = std::thread([yo, m, c, r] {
        const bool ok = r == 1 || (r == 0 && m->esperar(*c));
        dispatch_async(dispatch_get_main_queue(), ^{
          [yo motorListo:ok];
        });
    });
}

- (void)motorListo:(BOOL)ok {
    if (_saliendo) return;
    _listo = ok;
    if (ok && _sigue) {}
    else if (ok) [self.web loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:NS([self url])]]];
    else [self ensenar:pagina_error(_motor)];
    std::printf("%s\n", ok ? ("Cece: the engine answers at " + [self url]).c_str() : ("Cece: " + _motor.error).c_str());
    std::fflush(stdout);
}

// Cada 3 s: si el motor que arrancó la app se cerró de golpe, lo abre otra vez; si se cierra siempre, lo dice (con su registro).
- (void)vigilar:(NSTimer *)t {
    if (_listo && _motor.propio && !_motor.vivo()) {
        _listo = NO;
        const bool otra = _motor.de_golpe() && _reabrir.toca();
        _motor.anotar_cierre(otra);
        if (otra) { [self arrancarMotorCallado:YES]; return; }
        _motor.error = "the engine has closed";
        [self ensenar:pagina_error(_motor)];
    }
}

// --- arrancar
- (void)applicationDidFinishLaunching:(NSNotification *)n {
    [self prepararMenu];
    const NSRect marco = NSMakeRect(0, 0, 1280, 860);
    self.ventana = [[NSWindow alloc] initWithContentRect:marco
                                               styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                         NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
                                                 backing:NSBackingStoreBuffered
                                                   defer:NO];
    self.ventana.title = @"Cece";
    self.ventana.delegate = self;
    self.ventana.minSize = NSMakeSize(640, 420);
    self.ventana.backgroundColor = [NSColor colorWithRed:15 / 255.0 green:17 / 255.0 blue:23 / 255.0 alpha:1];
    // Dónde estaba: la guarda macOS (y, para la primera vez, centrada).
    if (![self.ventana setFrameUsingName:@"CeceVentana"]) [self.ventana center];
    [self.ventana setFrameAutosaveName:@"CeceVentana"];
    WKWebViewConfiguration * conf = [WKWebViewConfiguration new];
    self.web = [[WKWebView alloc] initWithFrame:marco configuration:conf];
    self.web.navigationDelegate = self;
    self.web.UIDelegate = self;
    self.web.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [self.web setValue:@NO forKey:@"drawsBackground"];
    self.ventana.contentView = self.web;
    // Sin el paquete .app (el programa suelto): su icono y que salga en el Dock como una app.
    const std::string icono = carpeta_programa() + "/cece-icono.png";
    if (existe(icono)) {
        NSImage * im = [[NSImage alloc] initWithContentsOfFile:NS(icono)];
        if (im) NSApp.applicationIconImage = im;
    }
    [self.ventana makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    _vigilante = [NSTimer scheduledTimerWithTimeInterval:3 target:self selector:@selector(vigilar:) userInfo:nil repeats:YES];
    // Ctrl+C o «kill»: como cerrar la ventana (el motor para de forma ordenada).
    const int sen[3] = {SIGINT, SIGTERM, SIGHUP};
    for (int i = 0; i < 3; ++i) {
        signal(sen[i], SIG_IGN);
        _senales[i] = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, (uintptr_t) sen[i], 0, dispatch_get_main_queue());
        dispatch_source_set_event_handler(_senales[i], ^{
          [NSApp terminate:nil];
        });
        dispatch_resume(_senales[i]);
    }
    [self arrancarMotor];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)a {
    return YES;
}
- (BOOL)applicationShouldHandleReopen:(NSApplication *)a hasVisibleWindows:(BOOL)v {
    [self.ventana makeKeyAndOrderFront:nil];
    return YES;
}

// --- salir: para el motor de forma ordenada (en otro hilo; la app espera sin bloquearse)
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)a {
    if (_saliendo) return NSTerminateNow;
    _saliendo = YES;
    _cancelar = true;
    [_vigilante invalidate];
    [self.ventana orderOut:nil];
    Motor * m = &_motor;
    std::thread * h = &_hilo;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      if (h->joinable()) h->join();
      m->parar();
      std::printf("Cece: parado\n");
      std::fflush(stdout);
      dispatch_async(dispatch_get_main_queue(), ^{
        [NSApp replyToApplicationShouldTerminate:YES];
      });
    });
    return NSTerminateLater;
}

// --- lo que se pulsa en sus páginas (cece:…) y los enlaces de fuera (al navegador)
- (void)webView:(WKWebView *)w
    decidePolicyForNavigationAction:(WKNavigationAction *)acc
                    decisionHandler:(void (^)(WKNavigationActionPolicy))decidir {
    const std::string url = acc.request.URL.absoluteString.UTF8String ?: "";
    if (url.rfind("cece:", 0) == 0) {
        decidir(WKNavigationActionPolicyCancel);
        if (url == "cece:reiniciar") [self arrancarMotor];
        else if (url == "cece:registro") [self abrirRegistro:nil];
        return;
    }
    if (!es_del_panel(url, _motor.puerto) && acc.request.URL) {
        decidir(WKNavigationActionPolicyCancel);
        [[NSWorkspace sharedWorkspace] openURL:acc.request.URL];
        return;
    }
    decidir(WKNavigationActionPolicyAllow);
}
// target=_blank y window.open: al navegador.
- (WKWebView *)webView:(WKWebView *)w
    createWebViewWithConfiguration:(WKWebViewConfiguration *)c
               forNavigationAction:(WKNavigationAction *)acc
                    windowFeatures:(WKWindowFeatures *)f {
    if (acc.request.URL) [[NSWorkspace sharedWorkspace] openURL:acc.request.URL];
    return nil;
}
// <input type=file> (adjuntar en el panel)
- (void)webView:(WKWebView *)w
    runOpenPanelWithParameters:(WKOpenPanelParameters *)p
              initiatedByFrame:(WKFrameInfo *)fr
             completionHandler:(void (^)(NSArray<NSURL *> *))fin {
    NSOpenPanel * op = [NSOpenPanel openPanel];
    op.allowsMultipleSelection = p.allowsMultipleSelection;
    op.canChooseDirectories = NO;
    [op beginSheetModalForWindow:self.ventana
               completionHandler:^(NSModalResponse r) {
                 fin(r == NSModalResponseOK ? op.URLs : nil);
               }];
}
// 🎤 El micrófono, solo para el panel de Cece (macOS pregunta la primera vez de todas formas)
- (void)webView:(WKWebView *)w
    requestMediaCapturePermissionForOrigin:(WKSecurityOrigin *)o
                          initiatedByFrame:(WKFrameInfo *)fr
                                      type:(WKMediaCaptureType)que
                           decisionHandler:(void (^)(WKPermissionDecision))decide API_AVAILABLE(macos(12.0)) {
    decide(que == WKMediaCaptureTypeMicrophone && [o.host isEqualToString:@"127.0.0.1"] ? WKPermissionDecisionGrant : WKPermissionDecisionPrompt);
}
// alert() y confirm() del panel
- (void)webView:(WKWebView *)w
    runJavaScriptAlertPanelWithMessage:(NSString *)msg
                      initiatedByFrame:(WKFrameInfo *)fr
                     completionHandler:(void (^)(void))fin {
    NSAlert * a = [NSAlert new];
    a.messageText = msg;
    [a runModal];
    fin();
}
- (void)webView:(WKWebView *)w
    runJavaScriptConfirmPanelWithMessage:(NSString *)msg
                        initiatedByFrame:(WKFrameInfo *)fr
                       completionHandler:(void (^)(BOOL))fin {
    NSAlert * a = [NSAlert new];
    a.messageText = msg;
    [a addButtonWithTitle:@"Aceptar"];
    [a addButtonWithTitle:@"Cancelar"];
    fin([a runModal] == NSAlertFirstButtonReturn);
}
@end

int main(int argc, char ** argv) {
    @autoreleasepool {
        NSApplication * a = [NSApplication sharedApplication];
        CeceApp * yo = [[CeceApp alloc] initConPuerto:puerto_de_args(argc, argv)];
        if (![yo tomar]) {
            std::printf("Cece is already open: bringing it to the front.\n");
            return 0;
        }
        a.activationPolicy = NSApplicationActivationPolicyRegular;
        a.delegate = yo;
        [a run];
    }
    return 0;
}
