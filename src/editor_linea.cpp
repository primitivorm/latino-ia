// editor_linea.cpp — implementación std::getline del REPL (PLAN_REPL.md, R5).
//
// R6 reemplaza esta implementación por un editor raw en TTY, con historial y
// colores; mientras tanto el comportamiento es el de cualquier filtro de
// texto: sin prompts si stdin no es un terminal (modo no interactivo).

#include "editor_linea.h"

EditorLinea::EditorLinea(std::istream& entrada, std::ostream& salida,
                         bool interactivo)
    : entrada_(entrada), salida_(salida), interactivo_(interactivo) {}

bool EditorLinea::leer(const std::string& prompt, std::string* linea) {
    if (interactivo_ && !prompt.empty()) {
        salida_ << prompt;
        salida_.flush();
    }

    if (!std::getline(entrada_, *linea)) {
        // EOF sin línea: en TTY baja de línea para que el mensaje de salida
        // no quede pegado al prompt recién impreso.
        if (interactivo_ && !prompt.empty()) {
            salida_ << '\n';
            salida_.flush();
        }
        return false;
    }

    // Defensivo: si la entrada llegó en modo binario con CRLF, el '\r' no es
    // parte de la línea.
    if (!linea->empty() && linea->back() == '\r') linea->pop_back();
    return true;
}
