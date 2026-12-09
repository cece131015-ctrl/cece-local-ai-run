// {{NOMBRE}} · {{HERRAMIENTA}} (C++: se compila solo la primera vez con c++/g++) - plugin de cece-local-ai-run
// Entrada (stdin): JSON con los argumentos; en una cadena de pasos, la salida del paso anterior.  Salida: stdout.
#include <iostream>
#include <iterator>
#include <regex>
#include <string>

int main() {
    std::string e((std::istreambuf_iterator<char>(std::cin)), std::istreambuf_iterator<char>());
    std::smatch m;
    std::string texto = std::regex_search(e, m, std::regex("\"texto\"\\s*:\\s*\"([^\"]*)\"")) ? m[1].str() : e;
    std::cout << "C++ recibió: " << texto << "\n";
}
