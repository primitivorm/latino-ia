#include "repl.h"

#include <iostream>
#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "sesion_repl.h"

namespace {

bool entradaEsTerminal() {
#ifdef _WIN32
    DWORD modo;
    return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &modo) != 0;
#else
    return isatty(STDIN_FILENO) != 0;
#endif
}

}  // namespace

int iniciarRepl(const OpcionesRepl& opciones) {
    const bool interactivo = opciones.interactivo && entradaEsTerminal();
    SesionRepl sesion;
    std::string linea;

    while (true) {
        if (interactivo) {
            std::cout << "latino> " << std::flush;
        }
        if (!std::getline(std::cin, linea)) break;
        sesion.evaluar(linea);
    }

    return 0;
}
