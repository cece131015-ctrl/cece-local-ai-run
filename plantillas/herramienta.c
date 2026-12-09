/* {{NOMBRE}} · {{HERRAMIENTA}} (C: se compila solo la primera vez con cc/gcc) - plugin de cece-local-ai-run
   Entrada (stdin): JSON con los argumentos; en una cadena de pasos, la salida del paso anterior.  Salida: stdout. */
#include <stdio.h>
#include <string.h>

int main(void) {
    static char e[65536];
    size_t n = fread(e, 1, sizeof e - 1, stdin);
    e[n] = 0;
    char * t = strstr(e, "\"texto\"");
    if (t && (t = strchr(t + 7, '"')) != NULL) {
        char * fin = strchr(++t, '"');
        if (fin) *fin = 0;
    } else {
        t = e;
    }
    printf("C recibió: %s\n", t);
    return 0;
}
