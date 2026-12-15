// editor_linea.h — lectura de líneas del REPL (PLAN_REPL.md, R5/R6).
//
// En R5 la implementación era std::getline. En R6, cuando stdin y stdout son
// terminales, se usa un editor raw (flechas, Inicio/Fin, Backspace/Delete,
// Ctrl-A/E/K/U/W/L/C/D), con historial persistido entre ejecuciones y colores
// ANSI (respetando NO_COLOR). Si el editor raw no puede activarse, se degrada
// a std::getline sin historial persistido ni colores. Con stdin redirigido
// nunca se imprimen prompts ni escapes.

#ifndef EDITOR_LINEA_H
#define EDITOR_LINEA_H

#include <cstddef>
#include <istream>
#include <ostream>
#include <string>
#include <vector>

enum class EstadoLectura {
    Leida,      // línea completa en *linea
    Eof,        // fin de entrada (Ctrl-D en línea vacía o EOF)
    Cancelada,  // Ctrl-C: el front-end descarta la línea/celda en curso
};

class EditorLinea {
public:
    // `interactivo` lo decide el front-end con la detección de terminal
    // (GetConsoleMode / isatty): si es false, leer() nunca imprime prompts.
    EditorLinea(std::istream& entrada, std::ostream& salida, bool interactivo);
    ~EditorLinea();

    EditorLinea(const EditorLinea&) = delete;
    EditorLinea& operator=(const EditorLinea&) = delete;

    // Lee una línea completa (sin el '\n'). En modo no interactivo (o si el
    // editor raw no pudo activarse) equivale a std::getline: si el buffer
    // termina a mitad de línea, esa última línea se devuelve igualmente.
    EstadoLectura leer(const std::string& prompt, std::string* linea);

    bool interactivo() const { return interactivo_; }
    bool colores() const { return colores_; }

    // Historial de líneas en memoria (se alimenta automáticamente en leer()).
    const std::vector<std::string>& historial() const { return historial_; }
    void agregarAlHistorial(const std::string& linea);

    // Persistencia: %APPDATA%\latino\historial.txt (Windows) o
    // $HOME/.latino_historial (Unix). Solo se lee/escribe en modo interactivo
    // con editor raw, para no contaminar tuberías ni pruebas.
    void cargarHistorial();
    void guardarHistorial() const;

    // Restaura el modo de terminal original (idempotente). Debe llamarse
    // antes de salir con _Exit, que no ejecuta destructores.
    void restaurarTerminal();

    // Limpia la pantalla (solo TTY; no-op en modo no interactivo).
    void limpiarPantalla();

    // Envuelve `texto` con `codigo` ANSI si los colores están activos.
    std::string color(const std::string& texto, const std::string& codigo) const;

private:
    EstadoLectura leerSimple(const std::string& prompt, std::string* linea);
    EstadoLectura leerRaw(const std::string& prompt, std::string* linea);
    void redibujar(const std::string& prompt);
    void escribirTerminal(const std::string& texto);
    void finDeLinea();
    void actualizarAncho();

    std::istream& entrada_;
    std::ostream& salida_;
    bool interactivo_ = false;
    bool modoRaw_ = false;
    bool colores_ = false;
    bool vt_ = false;

    std::vector<std::string> historial_;

    // Estado de la línea en edición (solo editor raw).
    std::string linea_;
    std::size_t cursor_ = 0;
    std::size_t historialPos_ = 0;
    std::string lineaGuardada_;
    std::size_t filaCursor_ = 0;
    std::size_t ancho_ = 80;
};

#endif  // EDITOR_LINEA_H
