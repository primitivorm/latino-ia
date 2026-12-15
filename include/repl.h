// repl.h — interfaz del REPL interactivo de Latino.

#ifndef REPL_H
#define REPL_H

#include <string>
#include <vector>

struct OpcionesRepl {
    bool interactivo = true;
    std::string backend = "llvm";
    std::vector<std::string> argumentos;
};

int iniciarRepl(const OpcionesRepl& opciones = {});

#endif  // REPL_H
