// ejecutor_proceso.h
//
// Ejecuta un programa ya compilado y espera su terminación, propagando su
// código de salida. Extraído de src/main.cpp (fase P1 de
// input/PLAN_MANEJADOR_PAQUETES.md) para que tanto la CLI legada como el
// manejador de paquetes lo reutilicen.

#ifndef EJECUTOR_PROCESO_H
#define EJECUTOR_PROCESO_H

#include <string>
#include <vector>

// Ejecuta `ejecutable` con `argumentos` (sin incluir el nombre del programa)
// y devuelve su código de salida. Si el proceso no se puede iniciar, informa
// por stderr y devuelve 1.
int ejecutarPrograma(const std::string& ejecutable,
                     const std::vector<std::string>& argumentos);

#endif  // EJECUTOR_PROCESO_H
