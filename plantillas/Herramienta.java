// {{NOMBRE}} · {{HERRAMIENTA}} (Java 11+: se ejecuta con «java Herramienta.java») - plugin de cece-local-ai-run
// Entrada (stdin): JSON con los argumentos; en una cadena de pasos, la salida del paso anterior.  Salida: stdout.
public class Herramienta {
    public static void main(String[] a) throws Exception {
        String e = new String(System.in.readAllBytes(), java.nio.charset.StandardCharsets.UTF_8);
        java.util.regex.Matcher m = java.util.regex.Pattern.compile("\"texto\"\\s*:\\s*\"([^\"]*)\"").matcher(e);
        String texto = m.find() ? m.group(1) : e.trim();
        java.io.PrintStream out = new java.io.PrintStream(System.out, true, "UTF-8");
        out.println("Java recibi\u00f3: " + texto);  // \u00f3 = ó: Java 17 en Windows lee el código en cp1252
    }
}
