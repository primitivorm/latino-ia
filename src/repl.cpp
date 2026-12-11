// repl.cpp — front-end mínimo del REPL (PLAN_REPL.md, R1).

#include "repl.h"

#include <iostream>
#include <string>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include "sesion_repl.h"

namespace {

bool esTerminalEntrada() {
#ifdef _WIN32
    return _isatty(_fileno(stdin)) != 0;
#else
    return isatty(fileno(stdin)) != 0;
#endif
}

}  // namespace

int iniciarRepl(const OpcionesRepl& opciones) {
    const bool interactivo = opciones.interactivo && esTerminalEntrada();
    SesionRepl sesion(std::cout, std::cerr);
    if (!sesion.errorInicial().empty()) {
        std::cerr << "Error: el REPL no pudo iniciar el JIT: "
                  << sesion.errorInicial() << '\n';
        return 1;
    }

    std::string buffer;
    while (true) {
        if (interactivo) {
            std::cout << (buffer.empty() ? "latino> " : "latino(continuacion)> ");
            std::cout.flush();
        }

        std::string linea;
        if (!std::getline(std::cin, linea)) break;

        buffer += linea;
        buffer.push_back('\n');

        ResultadoCelda resultado = sesion.evaluar(buffer);
        if (resultado.estado == EstadoCelda::Incompleta) continue;

        buffer.clear();
        if (resultado.estado == EstadoCelda::ErrorInterno) return 1;
    }

    return 0;
}
