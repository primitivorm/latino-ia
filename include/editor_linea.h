// editor_linea.h — lectura de líneas del REPL (PLAN_REPL.md, R5).
//
// En R5 la implementación es std::getline: sin modo raw, sin historial de
// teclado y sin colores. R6 la amplía con un editor de línea real (flechas,
// Ctrl-*, historial persistido y colores ANSI) para terminales TTY; el flag
// `interactivo` permite que el front-end imprima prompts solo en TTY.

#ifndef EDITOR_LINEA_H
#define EDITOR_LINEA_H

#include <istream>
#include <ostream>
#include <string>

class EditorLinea {
public:
    // `interactivo` lo decide el front-end con la detección de terminal
    // (GetConsoleMode / isatty): si es false, leer() nunca imprime prompts.
    EditorLinea(std::istream& entrada, std::ostream& salida, bool interactivo);

    // Lee una línea completa (sin el '\n'). Devuelve false en EOF. Si el
    // buffer de entrada termina a mitad de línea, esa última línea se
    // devuelve igualmente (como std::getline) y el siguiente leer() da EOF.
    bool leer(const std::string& prompt, std::string* linea);

    bool interactivo() const { return interactivo_; }

private:
    std::istream& entrada_;
    std::ostream& salida_;
    bool interactivo_ = false;
};

#endif  // EDITOR_LINEA_H
