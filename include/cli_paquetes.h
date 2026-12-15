// cli_paquetes.h — parseo de opciones de los subcomandos del manejador de
// paquetes (PLAN_REPL.md, R5).
//
// La CLI de `main.cpp` (`latino nuevo/construir/ejecutar`) y el modo `]` del
// REPL comparten este parseo para que acepten exactamente las mismas opciones
// y produzcan los mismos diagnósticos. Los argumentos llegan sin el nombre del
// subcomando: para `latino construir --release` es {"--release"}.

#ifndef CLI_PAQUETES_H
#define CLI_PAQUETES_H

#include <ostream>
#include <string>
#include <vector>

#include "manejador_paquetes.h"

// `nuevo`: [--bin | --binario] [--lib | --biblioteca] <nombre>. Los flags
// pueden ir antes o después del nombre.
//
// Devuelve 0 si las opciones son válidas y 2 si no lo son; en ese caso ya se
// imprimieron el diagnóstico y la ayuda en `errores` (el llamador solo
// propaga el código).
int parsearOpcionesNuevo(const std::vector<std::string>& argumentos,
                         OpcionesNuevo* opciones, std::ostream& errores);

// `construir`/`ejecutar`:
//   [--release | --produccion | --perfil <depuracion|produccion>]
//   [--backend <c|llvm>] [--runtime <dir>] [--manifiesto <ruta>]
//
// Con `permiteArgumentos` (`ejecutar`), lo que sigue al primer `--` se copia
// tal cual a `argumentosPrograma`; sin él (`construir`), `--`, cualquier
// posicional y cualquier opción desconocida son un error de uso.
//
// Devuelve 0 si las opciones son válidas y 2 si no lo son (diagnóstico y
// ayuda ya impresos en `errores`).
int parsearOpcionesConstruir(const std::vector<std::string>& argumentos,
                             const char* comando, bool permiteArgumentos,
                             OpcionesConstruir* opciones,
                             std::vector<std::string>* argumentosPrograma,
                             std::ostream& errores);

#endif  // CLI_PAQUETES_H
