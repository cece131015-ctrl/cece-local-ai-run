// {{NOMBRE}} · {{HERRAMIENTA}} (Go: se ejecuta con «go run») - plugin de cece-local-ai-run
// Entrada (stdin): JSON con los argumentos; en una cadena de pasos, la salida del paso anterior.  Salida: stdout.
package main

import (
	"encoding/json"
	"fmt"
	"io"
	"os"
	"strings"
)

func main() {
	b, _ := io.ReadAll(os.Stdin)
	texto := string(b)
	var datos map[string]interface{}
	if json.Unmarshal(b, &datos) == nil {
		if t, ok := datos["texto"].(string); ok {
			texto = t
		}
	}
	fmt.Println("Go recibió:", strings.TrimSpace(texto))
}
