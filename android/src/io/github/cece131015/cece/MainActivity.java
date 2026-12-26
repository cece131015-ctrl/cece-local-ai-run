// Cece for Android: the phone page of cece (http://PC:8090/movil) in its own app, with what a page can't do by itself:
//   - it finds the computer on the Wi-Fi, also when the router gives it another address (and only trusts the one it was paired with);
//   - the microphone, to talk to the AI (Android's browser only gives it to https pages);
//   - videos in full screen and on their side, with the screen on;
//   - it updates itself from the computer (Android asks before installing anything).
// It's installed from the computer too: http://PC:8090/app (panel/instalar.html).
// The pairing itself (the 6-digit code) is done by the page, as in the browser, and its key stays in the app.
package io.github.cece131015.cece;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.app.DownloadManager;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.DialogInterface;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.SharedPreferences;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageInstaller;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.MediaRecorder;
import android.media.audiofx.AcousticEchoCanceler;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.text.InputType;
import android.util.Base64;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.webkit.CookieManager;
import android.webkit.DownloadListener;
import android.webkit.JavascriptInterface;
import android.webkit.URLUtil;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceError;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.NetworkInterface;
import java.net.Socket;
import java.net.URL;
import java.security.MessageDigest;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.TimeUnit;

public class MainActivity extends Activity {
    private static final int ELEGIR_ARCHIVOS = 1, PEDIR_MICROFONO = 2, PUERTO = 8090;
    private static final int TEXTO = Color.rgb(237, 237, 239), TENUE = Color.rgb(148, 148, 156), PANEL = Color.rgb(21, 21, 23), BORDE = Color.rgb(39, 39, 42);

    private SharedPreferences prefs;
    private FrameLayout raiz;
    private WebView web;
    private View conectar;                    // the screen to choose the computer (over the page)
    private LinearLayout encontrados;
    private TextView aviso;
    private ValueCallback<Uri[]> subida;
    private View pantallaCompleta;
    private WebChromeClient.CustomViewCallback cerrarPantallaCompleta;
    private volatile Thread oido;             // the microphone, while it's on
    private volatile boolean buscando, actualizando;

    @Override
    protected void onCreate(Bundle guardado) {
        super.onCreate(guardado);
        prefs = getSharedPreferences("cece", Context.MODE_PRIVATE);
        raiz = new FrameLayout(this);
        raiz.setBackgroundColor(Color.BLACK);
        // (the page stays between the bars of the system and above the keyboard)
        raiz.setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener() {
            @Override
            @SuppressWarnings("deprecation")
            public WindowInsets onApplyWindowInsets(View v, WindowInsets i) {
                if (pantallaCompleta != null) v.setPadding(0, 0, 0, 0);
                else v.setPadding(i.getSystemWindowInsetLeft(), i.getSystemWindowInsetTop(), i.getSystemWindowInsetRight(), i.getSystemWindowInsetBottom());
                return i.consumeSystemWindowInsets();
            }
        });
        setContentView(raiz);
        // (only this app and Android's installer can send it: RECEIVER_NOT_EXPORTED, from Android 13)
        if (Build.VERSION.SDK_INT >= 33) registerReceiver(instalador, new IntentFilter(INSTALAR), Context.RECEIVER_NOT_EXPORTED);
        else registerReceiver(instalador, new IntentFilter(INSTALAR));
        String url = prefs.getString("url", null);
        if (url == null) elegirPc(null);
        else abrir(url);
        // (opened again from the recent apps, Android gives the old link: its code isn't valid any more)
        if (guardado == null && (getIntent().getFlags() & Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY) == 0) porEnlace(getIntent());
    }

    @Override
    protected void onNewIntent(Intent i) {
        super.onNewIntent(i);
        porEnlace(i);
    }

    // A link opened the app: http://PC:8090/movil#c=CODE (the QR code of the computer) or cece://conectar?url=… (the button of the page that
    // installs the app).  Any web page can have a link like that, and the page of the computer can use the microphone: so a computer that isn't
    // the one of this phone is only opened if you say so.
    private void porEnlace(Intent i) {
        Uri u = i == null || !Intent.ACTION_VIEW.equals(i.getAction()) ? null : i.getData();
        if (u != null && "cece".equals(u.getScheme())) u = u.isHierarchical() && u.getQueryParameter("url") != null ? Uri.parse(u.getQueryParameter("url")) : null;
        if (u == null || u.getHost() == null || u.getPath() == null || !u.getPath().startsWith("/movil")) return;
        if (!"http".equals(u.getScheme()) && !"https".equals(u.getScheme())) return;
        final String url = normalizar(u.toString());
        if (url == null) return;
        if (mismoPc(Uri.parse(url))) { abrir(url); return; }
        new AlertDialog.Builder(this)
            .setTitle("Connect to " + u.getHost() + "?")
            .setMessage("Do it only if it's your computer.")
            .setPositiveButton("Connect", new DialogInterface.OnClickListener() {
                @Override
                public void onClick(DialogInterface d, int cual) { abrir(url); }
            })
            .setNegativeButton("Cancel", null)
            .show();
    }

    // «192.168.1.20», «192.168.1.20:8090» or a whole address → http://192.168.1.20:8090/movil
    static String normalizar(String t) {
        String s = t.trim();
        if (s.isEmpty()) return null;
        if (!s.startsWith("http://") && !s.startsWith("https://")) s = "http://" + s;
        Uri u = Uri.parse(s);
        if (u.getHost() == null || u.getHost().isEmpty()) return null;
        String puerto = u.getPort() > 0 ? ":" + u.getPort() : u.getScheme().equals("https") ? "" : ":" + PUERTO;
        return u.getScheme() + "://" + u.getHost() + puerto + "/movil" + (u.getFragment() != null ? "#" + u.getFragment() : "");
    }

    // ---------------------------------------------------------------- choosing the computer
    private int dp(float n) { return Math.round(n * getResources().getDisplayMetrics().density); }

    private GradientDrawable caja(int fondo, int borde, float radio) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(fondo);
        g.setCornerRadius(dp(radio));
        if (borde != 0) g.setStroke(dp(1), borde);
        return g;
    }

    private TextView texto(String t, float tam, int color) {
        TextView v = new TextView(this);
        v.setText(t);
        v.setTextSize(tam);
        v.setTextColor(color);
        v.setGravity(Gravity.CENTER);
        v.setLineSpacing(0, 1.2f);
        return v;
    }

    private Button boton(String t, boolean principal) {
        Button b = new Button(this);
        b.setText(t);
        b.setAllCaps(false);
        b.setTextSize(15.5f);
        b.setStateListAnimator(null);
        b.setTextColor(principal ? Color.BLACK : TEXTO);
        b.setBackground(caja(principal ? TEXTO : PANEL, principal ? 0 : BORDE, 12));
        return b;
    }

    private LinearLayout.LayoutParams fila(int arriba) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        p.topMargin = dp(arriba);
        return p;
    }

    private void elegirPc(String error) {
        quitarConectar();
        LinearLayout c = new LinearLayout(this);
        c.setOrientation(LinearLayout.VERTICAL);
        c.setGravity(Gravity.CENTER_HORIZONTAL);
        c.setPadding(dp(26), dp(40), dp(26), dp(30));
        ImageView gorro = new ImageView(this);
        gorro.setImageResource(R.drawable.gorro);
        c.addView(gorro, new LinearLayout.LayoutParams(dp(120), dp(120)));
        c.addView(texto("Connect to your computer", 24, TEXTO), fila(0));
        c.addView(texto("Open Cece on the computer, with the phone on the same Wi-Fi.", 15, TENUE), fila(8));
        aviso = texto(error == null ? "" : error, 14, Color.rgb(255, 107, 99));
        c.addView(aviso, fila(12));
        encontrados = new LinearLayout(this);
        encontrados.setOrientation(LinearLayout.VERTICAL);
        c.addView(encontrados, fila(4));
        final EditText campo = new EditText(this);
        campo.setHint("192.168.1.20");
        campo.setHintTextColor(TENUE);
        campo.setTextColor(TEXTO);
        campo.setTextSize(17);
        campo.setSingleLine(true);
        campo.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        campo.setBackground(caja(PANEL, BORDE, 12));
        campo.setPadding(dp(16), dp(14), dp(16), dp(14));
        String antes = prefs.getString("url", null);
        if (antes != null) campo.setText(Uri.parse(antes).getHost());
        c.addView(texto("Or type its address (it's in Cece, in More, Phone)", 14, TENUE), fila(24));
        c.addView(campo, fila(8));
        Button si = boton("Connect", true);
        si.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                String url = normalizar(campo.getText().toString());
                if (url == null) aviso.setText("That address doesn't look right.");
                else abrir(url);
            }
        });
        c.addView(si, fila(12));
        if (antes != null && web != null) {
            Button no = boton("Back", false);
            no.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) { quitarConectar(); web.reload(); }
            });
            c.addView(no, fila(10));
        }
        ScrollView s = new ScrollView(this);
        s.setFillViewport(true);
        s.setBackgroundColor(Color.BLACK);
        s.addView(c);
        conectar = s;
        raiz.addView(s, lleno());
        buscar();
    }

    private void quitarConectar() {
        if (conectar != null) raiz.removeView(conectar);
        conectar = null;
        encontrados = null;
    }

    private static FrameLayout.LayoutParams lleno() {
        return new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT);
    }

    // ---------------------------------------------------------------- finding it on the Wi-Fi
    private String llave() {  // (the key of the pairing, which the page keeps in a cookie)
        String url = prefs.getString("url", null), c = url == null ? null : CookieManager.getInstance().getCookie(url);
        if (c != null)
            for (String p : c.split(";"))
                if (p.trim().startsWith("cece_movil=")) return p.trim().substring(11);
        return null;
    }

    private static String sha256(String t) throws Exception {
        StringBuilder r = new StringBuilder();
        for (byte b : MessageDigest.getInstance("SHA-256").digest(t.getBytes("UTF-8"))) r.append(String.format("%02x", b));
        return r.toString();
    }

    private static List<String> miRed() {
        List<String> r = new ArrayList<>();
        try {
            for (NetworkInterface n : Collections.list(NetworkInterface.getNetworkInterfaces())) {
                if (!n.isUp() || n.isLoopback()) continue;
                for (InetAddress a : Collections.list(n.getInetAddresses()))
                    if (a instanceof Inet4Address && a.isSiteLocalAddress()) {
                        String ip = a.getHostAddress(), base = ip.substring(0, ip.lastIndexOf('.') + 1);
                        for (int i = 1; i < 255; i++) if (!(base + i).equals(ip) && !r.contains(base + i)) r.add(base + i);
                    }
            }
        } catch (Exception e) { /* no network */ }
        return r;
    }

    // Asks every address of the network if it's Cece.  The one this phone was paired with proves it (without the key ever travelling), and then the
    // app goes there by itself; the others are only shown, to choose one.
    private void buscar() {
        if (buscando) return;
        buscando = true;
        final String llave = llave();
        byte[] azar = new byte[16];
        new SecureRandom().nextBytes(azar);
        final StringBuilder reto = new StringBuilder();
        for (byte b : azar) reto.append(String.format("%02x", b));
        new Thread(new Runnable() {
            @Override
            public void run() {
                ExecutorService a = Executors.newFixedThreadPool(48);
                for (final String ip : miRed())
                    a.execute(new Runnable() {
                        @Override
                        public void run() { mirar(ip, reto.toString(), llave); }
                    });
                a.shutdown();
                try { a.awaitTermination(25, TimeUnit.SECONDS); } catch (InterruptedException e) { /* closing */ }
                buscando = false;
            }
        }).start();
    }

    private void mirar(final String ip, String reto, String llave) {
        try {
            Socket s = new Socket();
            try { s.connect(new InetSocketAddress(ip, PUERTO), 700); } finally { s.close(); }
            HttpURLConnection h = (HttpURLConnection) new URL("http://" + ip + ":" + PUERTO + "/movil/hola?reto=" + reto).openConnection();
            h.setConnectTimeout(1500);
            h.setReadTimeout(2500);
            if (h.getResponseCode() != 200) return;
            ByteArrayOutputStream b = new ByteArrayOutputStream();
            InputStream in = h.getInputStream();
            byte[] t = new byte[4096];
            for (int n; (n = in.read(t)) > 0 && b.size() < 65536; ) b.write(t, 0, n);
            final String dice = b.toString("UTF-8");
            if (!dice.contains("\"cece\":true")) return;
            final boolean mio = llave != null && dice.contains(sha256("cece-movil|" + reto + "|" + llave));
            final String suya = llave;
            runOnUiThread(new Runnable() {
                @Override
                public void run() {
                    if (mio) mudar(ip, suya);
                    else ensenar(ip);
                }
            });
        } catch (Exception e) { /* nobody there */ }
    }

    // My computer, at its new address: the pairing goes with it.
    private void mudar(String ip, String llave) {
        String url = "http://" + ip + ":" + PUERTO + "/movil", antes = prefs.getString("url", "");
        if (url.equals(antes) && conectar == null) return;
        CookieManager.getInstance().setCookie(url, "cece_movil=" + llave + "; Path=/; Max-Age=315360000; HttpOnly; SameSite=Strict");
        abrir(url);
    }

    private void ensenar(final String ip) {
        if (encontrados == null) return;
        if (encontrados.getChildCount() == 0) encontrados.addView(texto("Found on your Wi-Fi", 14, TENUE), fila(10));
        Button b = boton("Cece at " + ip, false);
        b.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) { abrir("http://" + ip + ":" + PUERTO + "/movil"); }
        });
        encontrados.addView(b, fila(8));
    }

    // ---------------------------------------------------------------- the page
    private void abrir(String url) {
        if (web == null) crearWeb();
        quitarConectar();
        String limpia = url.contains("#") ? url.substring(0, url.indexOf('#')) : url;  // (the code is used once, by the page)
        prefs.edit().putString("url", limpia).apply();
        web.loadUrl(url);
    }

    private boolean mismoPc(Uri u) {
        String guardada = prefs.getString("url", null);
        if (guardada == null || u.getHost() == null) return false;
        Uri g = Uri.parse(guardada);
        return u.getHost().equals(g.getHost()) && u.getPort() == g.getPort() && u.getScheme().equals(g.getScheme());
    }

    private void crearWeb() {
        web = new WebView(this);
        web.setBackgroundColor(Color.BLACK);
        raiz.addView(web, 0, lleno());
        WebSettings w = web.getSettings();
        w.setJavaScriptEnabled(true);
        w.setDomStorageEnabled(true);
        w.setMediaPlaybackRequiresUserGesture(false);
        w.setAllowFileAccess(false);
        w.setAllowContentAccess(false);
        w.setUserAgentString(w.getUserAgentString() + " CeceAndroid/" + version());
        CookieManager.getInstance().setAcceptCookie(true);
        web.addJavascriptInterface(new Puente(), "CeceApp");  // (only the page of the computer is opened here: see shouldOverrideUrlLoading)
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
                if (q.isForMainFrame()) elegirPc("I can't reach " + q.getUrl().getHost() + ". Looking for your computer on the Wi-Fi…");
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

            // The player in full screen.
            @Override
            public void onShowCustomView(View vista, CustomViewCallback cerrar) {
                if (pantallaCompleta != null) { cerrar.onCustomViewHidden(); return; }
                pantallaCompleta = vista;
                cerrarPantallaCompleta = cerrar;
                vista.setBackgroundColor(Color.BLACK);
                raiz.setPadding(0, 0, 0, 0);
                raiz.addView(vista, lleno());
                barras(false);
            }

            @Override
            public void onHideCustomView() {
                if (pantallaCompleta == null) return;
                raiz.removeView(pantallaCompleta);
                pantallaCompleta = null;
                barras(true);
                setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED);
                raiz.requestApplyInsets();
                if (cerrarPantallaCompleta != null) cerrarPantallaCompleta.onCustomViewHidden();
                cerrarPantallaCompleta = null;
            }
        });
        // Downloads go to the phone's Downloads folder (with the key of the pairing).
        web.setDownloadListener(new DownloadListener() {
            @Override
            public void onDownloadStart(String url, String agente, String disposicion, String tipo, long bytes) {
                if (!mismoPc(Uri.parse(url))) return;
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

    @SuppressWarnings("deprecation")
    private void barras(boolean ver) {
        getWindow().getDecorView().setSystemUiVisibility(ver ? 0 : View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                                                                  | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
    }

    private void js(final String codigo) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() { if (web != null) web.evaluateJavascript(codigo, null); }
        });
    }

    // ---------------------------------------------------------------- 📲 a new version, from the computer
    private static final String INSTALAR = "io.github.cece131015.cece.INSTALAR";

    private String version() {
        try { return getPackageManager().getPackageInfo(getPackageName(), 0).versionName; } catch (PackageManager.NameNotFoundException e) { return "0"; }
    }

    private void decir(final String t) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() { Toast.makeText(MainActivity.this, t, Toast.LENGTH_LONG).show(); }
        });
    }

    private static byte[] bajar(String url, int tope) throws IOException {
        HttpURLConnection h = (HttpURLConnection) new URL(url).openConnection();
        h.setConnectTimeout(8000);
        h.setReadTimeout(60000);
        if (h.getResponseCode() != 200) throw new IOException("the computer doesn't have it (" + h.getResponseCode() + ")");
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        InputStream in = h.getInputStream();
        byte[] t = new byte[65536];
        for (int n; (n = in.read(t)) > 0; ) {
            if (b.size() + n > tope) throw new IOException("it's too big");
            b.write(t, 0, n);
        }
        in.close();
        return b.toByteArray();
    }

    // Downloads the app that the computer has and gives it to Android's installer, which asks before doing anything and only takes this same app
    // (its name and its signature) in a version that isn't older.
    private void actualizar() {
        final String url = prefs.getString("url", null);
        if (url == null || actualizando) return;
        actualizando = true;
        new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    byte[] apk = bajar(url + "/cece.apk", 100 << 20);
                    PackageInstaller i = getPackageManager().getPackageInstaller();
                    PackageInstaller.SessionParams p = new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
                    p.setAppPackageName(getPackageName());
                    p.setSize(apk.length);
                    int id = i.createSession(p);
                    PackageInstaller.Session s = i.openSession(id);
                    try {
                        OutputStream o = s.openWrite("cece.apk", 0, apk.length);
                        o.write(apk);
                        s.fsync(o);
                        o.close();
                        // (Android fills in how it went: it has to be able to change it)
                        int cambia = Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0;
                        s.commit(PendingIntent.getBroadcast(MainActivity.this, id, new Intent(INSTALAR).setPackage(getPackageName()),
                                                            PendingIntent.FLAG_UPDATE_CURRENT | cambia).getIntentSender());
                    } finally { s.close(); }
                } catch (Exception e) {
                    decir("Can't update: " + e.getMessage());
                }
                actualizando = false;
            }
        }).start();
    }

    private final BroadcastReceiver instalador = new BroadcastReceiver() {
        @Override
        @SuppressWarnings("deprecation")
        public void onReceive(Context c, Intent i) {
            int como = i.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
            if (como == PackageInstaller.STATUS_PENDING_USER_ACTION) {  // Android's own question: «Do you want to update this app?»
                Intent pregunta = i.getParcelableExtra(Intent.EXTRA_INTENT);
                if (pregunta != null) startActivity(pregunta);
            } else if (como == PackageInstaller.STATUS_FAILURE_CONFLICT || como == PackageInstaller.STATUS_FAILURE_INCOMPATIBLE) {
                decir("This app was signed with another key: uninstall it and install it again from the computer");
            } else if (como != PackageInstaller.STATUS_SUCCESS && como != PackageInstaller.STATUS_FAILURE_ABORTED) {
                decir("Can't update: " + i.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE));
            }
        }
    };

    // ---------------------------------------------------------------- what the page can ask for (panel/voz.js, medios.js and movil.html)
    private class Puente {
        @JavascriptInterface
        public void actualizar() { MainActivity.this.actualizar(); }

        @JavascriptInterface
        public void buscar() {
            runOnUiThread(new Runnable() {
                @Override
                public void run() { MainActivity.this.buscar(); }
            });
        }

        @JavascriptInterface
        public void cambiar() {
            runOnUiThread(new Runnable() {
                @Override
                public void run() { elegirPc(null); }
            });
        }

        @JavascriptInterface
        public void microfono(final boolean si) {
            runOnUiThread(new Runnable() {
                @Override
                public void run() {
                    if (!si) { callarMicrofono(); return; }
                    if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED) abrirMicrofono();
                    else requestPermissions(new String[] {Manifest.permission.RECORD_AUDIO}, PEDIR_MICROFONO);
                }
            });
        }

        // While a video plays: the screen stays on, and in full screen the wide ones go on their side.
        @JavascriptInterface
        public void pantalla(final boolean encendida) {
            runOnUiThread(new Runnable() {
                @Override
                public void run() {
                    if (encendida) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                    else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                }
            });
        }

        @JavascriptInterface
        public void apaisado(final boolean si) {
            runOnUiThread(new Runnable() {
                @Override
                public void run() { setRequestedOrientation(si ? ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE : ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED); }
            });
        }
    }

    // ---------------------------------------------------------------- the microphone: 16 kHz, 16 bits, to the page
    private void abrirMicrofono() {
        if (oido != null) { js("window.microListo && microListo(true)"); return; }
        final int hz = 16000, trozo = hz / 25 * 2;  // (40 ms)
        final AudioRecord g;
        try {
            int min = AudioRecord.getMinBufferSize(hz, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT);
            g = new AudioRecord(MediaRecorder.AudioSource.VOICE_COMMUNICATION, hz, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT, Math.max(min, trozo * 8));
            if (g.getState() != AudioRecord.STATE_INITIALIZED) throw new IllegalStateException();
            if (AcousticEchoCanceler.isAvailable()) {  // (so it doesn't hear itself)
                AcousticEchoCanceler e = AcousticEchoCanceler.create(g.getAudioSessionId());
                if (e != null) e.setEnabled(true);
            }
            g.startRecording();
        } catch (RuntimeException e) {
            js("window.microListo && microListo(false)");
            return;
        }
        oido = new Thread(new Runnable() {
            @Override
            public void run() {
                byte[] b = new byte[trozo];
                while (oido == Thread.currentThread()) {
                    int n = 0;
                    while (n < b.length) {
                        int k = g.read(b, n, b.length - n);
                        if (k <= 0) break;
                        n += k;
                    }
                    if (n < b.length) break;
                    js("window.oirPcm && oirPcm('" + Base64.encodeToString(b, Base64.NO_WRAP) + "')");
                }
                try { g.stop(); } catch (IllegalStateException e) { /* already stopped */ }
                g.release();
            }
        });
        oido.start();
        js("window.microListo && microListo(true)");
    }

    private void callarMicrofono() { oido = null; }

    @Override
    public void onRequestPermissionsResult(int pedido, String[] permisos, int[] dados) {
        if (pedido != PEDIR_MICROFONO) return;
        if (dados.length > 0 && dados[0] == PackageManager.PERMISSION_GRANTED) abrirMicrofono();
        else js("window.microListo && microListo(false)");
    }

    // ---------------------------------------------------------------- the activity
    @Override
    protected void onActivityResult(int pedido, int resultado, Intent datos) {
        if (pedido == ELEGIR_ARCHIVOS && subida != null) {
            Uri[] r = WebChromeClient.FileChooserParams.parseResult(resultado, datos);
            if (datos != null && datos.getClipData() != null && datos.getClipData().getItemCount() > 0) {  // (several files)
                r = new Uri[datos.getClipData().getItemCount()];
                for (int i = 0; i < r.length; i++) r[i] = datos.getClipData().getItemAt(i).getUri();
            }
            subida.onReceiveValue(r);
            subida = null;
            return;
        }
        super.onActivityResult(pedido, resultado, datos);
    }

    @Override
    public void onBackPressed() {
        if (pantallaCompleta != null && web != null) { web.evaluateJavascript("document.exitFullscreen && document.exitFullscreen()", null); return; }
        if (conectar != null && web != null && prefs.getString("url", null) != null) { quitarConectar(); web.reload(); return; }
        if (web != null && web.canGoBack()) { web.goBack(); return; }
        super.onBackPressed();
    }

    @Override
    protected void onStop() {
        super.onStop();
        if (oido != null) js("window.cerrarVoz && cerrarVoz()");  // (never listening where you can't see it)
        callarMicrofono();
        CookieManager.getInstance().flush();
    }

    @Override
    protected void onDestroy() {
        callarMicrofono();
        unregisterReceiver(instalador);
        if (web != null) web.destroy();
        super.onDestroy();
    }
}
