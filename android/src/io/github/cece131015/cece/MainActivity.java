// Cece for Android: the phone panel of cece (http://PC:8090/movil) in its own app.  First time: type the address shown
// in cece → Phone (or open the QR link with the camera: Android offers this app).  Then it remembers the PC; the pairing
// itself (the 6-digit code) is done by the page, as in the browser, and its cookie stays in the app.
package io.github.cece131015.cece;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.DownloadManager;
import android.content.Context;
import android.content.DialogInterface;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.text.InputType;
import android.view.Menu;
import android.view.MenuItem;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.webkit.CookieManager;
import android.webkit.DownloadListener;
import android.webkit.URLUtil;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceError;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

public class MainActivity extends Activity {
    private static final int ELEGIR_ARCHIVOS = 1;
    private static final int MENU_PC = 1, MENU_RECARGAR = 2;

    private SharedPreferences prefs;
    private FrameLayout raiz;
    private WebView web;
    private ValueCallback<Uri[]> subida;
    private View pantallaCompleta;
    private WebChromeClient.CustomViewCallback cerrarPantallaCompleta;

    @Override
    protected void onCreate(Bundle guardado) {
        super.onCreate(guardado);
        prefs = getSharedPreferences("cece", Context.MODE_PRIVATE);
        raiz = new FrameLayout(this);
        raiz.setBackgroundColor(Color.rgb(11, 14, 19));
        setContentView(raiz);
        String url = deEnlace(getIntent());
        if (url == null) url = prefs.getString("url", null);
        if (url == null) pedirDireccion(null);
        else abrir(url);
    }

    @Override
    protected void onNewIntent(Intent i) {
        super.onNewIntent(i);
        String url = deEnlace(i);
        if (url != null) abrir(url);
    }

    // http://PC:8090/movil#c=CODE from the QR code (or a link): the address of the phone panel.
    private static String deEnlace(Intent i) {
        if (i == null || i.getData() == null) return null;
        Uri u = i.getData();
        if (u.getPath() == null || !u.getPath().startsWith("/movil")) return null;
        return u.toString();
    }

    // «192.168.1.20», «192.168.1.20:8090» or a whole address → http://192.168.1.20:8090/movil
    static String normalizar(String t) {
        String s = t.trim();
        if (s.isEmpty()) return null;
        if (!s.startsWith("http://") && !s.startsWith("https://")) s = "http://" + s;
        Uri u = Uri.parse(s);
        if (u.getHost() == null || u.getHost().isEmpty()) return null;
        int puerto = u.getPort() > 0 ? u.getPort() : 8090;
        return u.getScheme() + "://" + u.getHost() + ":" + puerto + "/movil" + (u.getFragment() != null ? "#" + u.getFragment() : "");
    }

    private void pedirDireccion(String error) {
        LinearLayout caja = new LinearLayout(this);
        caja.setOrientation(LinearLayout.VERTICAL);
        int p = (int) (20 * getResources().getDisplayMetrics().density);
        caja.setPadding(p, p / 2, p, 0);
        TextView ayuda = new TextView(this);
        ayuda.setText((error != null ? error + "\n\n" : "") +
                      "Type the address shown on your PC in cece → 📱 Phone (the PC and this phone on the same Wi-Fi), "
                      + "or scan its QR code with the camera and open it with Cece.");
        caja.addView(ayuda);
        final EditText campo = new EditText(this);
        campo.setHint("192.168.1.20:8090");
        campo.setSingleLine(true);
        campo.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        String antes = prefs.getString("url", null);
        if (antes != null) campo.setText(Uri.parse(antes).getHost() + ":" + Uri.parse(antes).getPort());
        caja.addView(campo);
        new AlertDialog.Builder(this)
            .setTitle("Connect to your PC")
            .setView(caja)
            .setCancelable(prefs.getString("url", null) != null)
            .setPositiveButton("Connect", new DialogInterface.OnClickListener() {
                @Override
                public void onClick(DialogInterface d, int w) {
                    String url = normalizar(campo.getText().toString());
                    if (url == null) pedirDireccion("That address doesn't look right.");
                    else abrir(url);
                }
            })
            .show();
    }

    private void abrir(String url) {
        if (web == null) crearWeb();
        // The PC is remembered without the code (the code is used once, by the page).
        Uri u = Uri.parse(url);
        prefs.edit().putString("url", u.getScheme() + "://" + u.getHost() + ":" + (u.getPort() > 0 ? u.getPort() : 8090) + "/movil").apply();
        web.loadUrl(url);
    }

    private boolean mismoPc(Uri u) {
        String guardada = prefs.getString("url", null);
        if (guardada == null || u.getHost() == null) return false;
        Uri g = Uri.parse(guardada);
        return u.getHost().equals(g.getHost()) && u.getPort() == g.getPort();
    }

    private void crearWeb() {
        web = new WebView(this);
        raiz.addView(web, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        WebSettings w = web.getSettings();
        w.setJavaScriptEnabled(true);
        w.setDomStorageEnabled(true);
        w.setMediaPlaybackRequiresUserGesture(false);
        w.setAllowFileAccess(false);
        w.setAllowContentAccess(false);
        w.setUserAgentString(w.getUserAgentString() + " CeceAndroid/1");
        CookieManager.getInstance().setAcceptCookie(true);
        web.setWebViewClient(new WebViewClient() {
            @Override
            public boolean shouldOverrideUrlLoading(WebView v, WebResourceRequest q) {
                if (mismoPc(q.getUrl())) return false;
                // Other pages (links in the chat…) open in the browser.
                try {
                    startActivity(new Intent(Intent.ACTION_VIEW, q.getUrl()));
                } catch (Exception e) {
                    Toast.makeText(MainActivity.this, "No app can open that link", Toast.LENGTH_SHORT).show();
                }
                return true;
            }

            @Override
            public void onReceivedError(WebView v, WebResourceRequest q, WebResourceError e) {
                if (q.isForMainFrame())
                    pedirDireccion("Can't reach cece at " + q.getUrl().getHost() + ":" + q.getUrl().getPort() +
                                   " (" + e.getDescription() + "). Is cece open on the PC and the phone on the same Wi-Fi?");
            }
        });
        web.setWebChromeClient(new WebChromeClient() {
            @Override
            public boolean onShowFileChooser(WebView v, ValueCallback<Uri[]> cb, FileChooserParams p) {
                if (subida != null) subida.onReceiveValue(null);
                subida = cb;
                Intent i = p.createIntent();
                i.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, p.getMode() == FileChooserParams.MODE_OPEN_MULTIPLE);
                try {
                    startActivityForResult(i, ELEGIR_ARCHIVOS);
                } catch (Exception e) {
                    subida = null;
                    return false;
                }
                return true;
            }

            // Full-screen videos from the library.
            @Override
            public void onShowCustomView(View vista, CustomViewCallback cerrar) {
                if (pantallaCompleta != null) { cerrar.onCustomViewHidden(); return; }
                pantallaCompleta = vista;
                cerrarPantallaCompleta = cerrar;
                raiz.addView(vista, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
                getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN | WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                if (getActionBar() != null) getActionBar().hide();
            }

            @Override
            public void onHideCustomView() {
                if (pantallaCompleta == null) return;
                raiz.removeView(pantallaCompleta);
                pantallaCompleta = null;
                getWindow().clearFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN | WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                if (getActionBar() != null) getActionBar().show();
                if (cerrarPantallaCompleta != null) cerrarPantallaCompleta.onCustomViewHidden();
                cerrarPantallaCompleta = null;
            }
        });
        // Downloads from the library go to the phone's Downloads folder (with the pairing cookie).
        web.setDownloadListener(new DownloadListener() {
            @Override
            public void onDownloadStart(String url, String agente, String disposicion, String tipo, long bytes) {
                try {
                    DownloadManager.Request r = new DownloadManager.Request(Uri.parse(url));
                    String galleta = CookieManager.getInstance().getCookie(url);
                    if (galleta != null) r.addRequestHeader("Cookie", galleta);
                    r.addRequestHeader("User-Agent", agente);
                    String nombre = URLUtil.guessFileName(url, disposicion, tipo);
                    r.setTitle(nombre);
                    r.setNotificationVisibility(DownloadManager.Request.VISIBILITY_VISIBLE_NOTIFY_COMPLETED);
                    r.setDestinationInExternalPublicDir(Environment.DIRECTORY_DOWNLOADS, nombre);
                    ((DownloadManager) getSystemService(Context.DOWNLOAD_SERVICE)).enqueue(r);
                    Toast.makeText(MainActivity.this, "Downloading " + nombre, Toast.LENGTH_SHORT).show();
                } catch (Exception e) {
                    Toast.makeText(MainActivity.this, "Can't download: " + e.getMessage(), Toast.LENGTH_LONG).show();
                }
            }
        });
    }

    @Override
    protected void onActivityResult(int pedido, int resultado, Intent datos) {
        if (pedido == ELEGIR_ARCHIVOS && subida != null) {
            subida.onReceiveValue(WebChromeClient.FileChooserParams.parseResult(resultado, datos));
            subida = null;
            return;
        }
        super.onActivityResult(pedido, resultado, datos);
    }

    @Override
    public boolean onCreateOptionsMenu(Menu m) {
        m.add(0, MENU_RECARGAR, 0, "Reload");
        m.add(0, MENU_PC, 1, "Change PC");
        return true;
    }

    @Override
    public boolean onOptionsItemSelected(MenuItem i) {
        if (i.getItemId() == MENU_PC) { pedirDireccion(null); return true; }
        if (i.getItemId() == MENU_RECARGAR && web != null) { web.reload(); return true; }
        return super.onOptionsItemSelected(i);
    }

    @Override
    public void onBackPressed() {
        if (pantallaCompleta != null && web != null) {
            web.getWebChromeClient().onHideCustomView();
            return;
        }
        if (web != null && web.canGoBack()) { web.goBack(); return; }
        super.onBackPressed();
    }

    @Override
    protected void onPause() {
        super.onPause();
        CookieManager.getInstance().flush();
    }
}
