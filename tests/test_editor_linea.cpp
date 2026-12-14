// test_editor_linea.cpp — pruebas unitarias de EditorLinea en modo no
// interactivo (PLAN_REPL.md, R6).
//
// El editor raw y la persistencia del historial requieren un terminal real;
// aquí se cubre el camino de tubería (std::getline) y las reglas del
// historial en memoria: sin prompts, sin ANSI, CRLF, última línea sin salto
// final, sin duplicados consecutivos y tope de 1000 entradas.

#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "editor_linea.h"

namespace {

int g_checks = 0;
int g_fallos = 0;

#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        ++g_checks;                                                           \
        if (!(cond)) {                                                        \
            ++g_fallos;                                                       \
            std::cerr << "  FALLO [linea " << __LINE__ << "]: " << msg        \
                      << "\n";                                                \
        }                                                                     \
    } while (0)

}  // namespace

int main() {
    // Lectura línea a línea sin prompts ni escapes; CRLF y última línea sin
    // '\n' se comportan como std::getline.
    {
        std::istringstream entrada("1 + 2\r\nx = 3\nultima");
        std::ostringstream salida;
        EditorLinea editor(entrada, salida, false);

        CHECK(!editor.interactivo(), "no interactivo");
        CHECK(!editor.colores(), "sin colores en modo no interactivo");
        CHECK(editor.color("hola", "\x1b[1;36m") == "hola",
              "color() no debe envolver sin colores");

        std::string linea;
        CHECK(editor.leer("latino> ", &linea) == EstadoLectura::Leida,
              "primera linea leida");
        CHECK(linea == "1 + 2", "CRLF recortado: '" << linea << "'");
        CHECK(editor.leer("latino> ", &linea) == EstadoLectura::Leida,
              "segunda linea leida");
        CHECK(linea == "x = 3", "segunda linea: '" << linea << "'");
        CHECK(editor.leer("latino(continuación)> ", &linea) ==
                  EstadoLectura::Leida,
              "ultima linea sin salto");
        CHECK(linea == "ultima", "ultima linea: '" << linea << "'");
        CHECK(editor.leer("latino> ", &linea) == EstadoLectura::Eof,
              "EOF tras la ultima linea");
        CHECK(salida.str().empty(),
              "sin prompts ni escapes por tuberia: '" << salida.str() << "'");

        // El historial conserva las líneas no vacías.
        CHECK(editor.historial().size() == 3, "historial con 3 entradas");
        if (editor.historial().size() == 3) {
            CHECK(editor.historial()[0] == "1 + 2", "entrada 1");
            CHECK(editor.historial()[1] == "x = 3", "entrada 2");
            CHECK(editor.historial()[2] == "ultima", "entrada 3");
        }

        // Sin terminal, :limpiar no emite ANSI.
        editor.limpiarPantalla();
        CHECK(salida.str().empty(), "limpiarPantalla no-op sin terminal");
    }

    // Líneas vacías o solo espacios no entran al historial; los duplicados
    // consecutivos se ignoran pero los no consecutivos se conservan.
    {
        std::istringstream entrada("x\n\n   \nx\ny\nx\n");
        std::ostringstream salida;
        EditorLinea editor(entrada, salida, false);
        std::string linea;
        while (editor.leer("", &linea) == EstadoLectura::Leida) {
        }
        const std::vector<std::string>& h = editor.historial();
        // Las líneas vacías/solo espacios no cuentan, así que la 'x' repetida
        // tras ellas sí es consecutiva en el historial y se descarta.
        CHECK(h.size() == 3, "historial sin vacios ni duplicados consecutivos: "
                                 << h.size());
        if (h.size() == 3) {
            CHECK(h[0] == "x" && h[1] == "y" && h[2] == "x",
                  "orden del historial");
        }
    }

    // Tope de 1000 entradas: se descartan las más antiguas.
    {
        std::istringstream entrada("");
        std::ostringstream salida;
        EditorLinea editor(entrada, salida, false);
        for (int i = 0; i < 1005; ++i)
            editor.agregarAlHistorial("linea " + std::to_string(i));
        CHECK(editor.historial().size() == 1000,
              "tope de 1000 entradas: " << editor.historial().size());
        if (!editor.historial().empty()) {
            CHECK(editor.historial().front() == "linea 5",
                  "se conservan las ultimas 1000: '"
                      << editor.historial().front() << "'");
            CHECK(editor.historial().back() == "linea 1004",
                  "ultima entrada: '" << editor.historial().back() << "'");
        }
    }

    std::cout << "Resultado: " << g_checks << " comprobaciones, " << g_fallos
              << " fallos\n";
    return g_fallos == 0 ? 0 : 1;
}
