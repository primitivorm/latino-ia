// manejador_paquetes.h
//
// Subcomandos del manejador de paquetes de `latino` (ver
// input/PLAN_MANEJADOR_PAQUETES.md). La fase P4 implementa `nuevo` y `ayuda`;
// `construir` y `ejecutar` llegan en P6/P7.
//
// Convenciones del plan (D9): los mensajes de progreso, rutas y errores van a
// stderr; stdout queda reservado para el programa del usuario. Códigos de
// salida: 0 éxito, 1 error de compilación/E/S/ejecución, 2 uso incorrecto o
// manifiesto inválido.

#ifndef MANEJADOR_PAQUETES_H
#define MANEJADOR_PAQUETES_H

#include <ostream>
#include <string>

// Opciones de `latino nuevo` ya separadas de los argumentos de la CLI.
struct OpcionesNuevo {
    // Nombre del paquete y, a la vez, del directorio que se crea.
    std::string nombre;
    // `--bin` y `--lib` tal como los pidió el usuario: el manejador detecta el
    // conflicto (ambos a la vez) y, si no se indicó ninguno, crea un binario.
    bool pedirBin = false;
    bool pedirLib = false;
    // Directorio donde crear el paquete. Vacío = directorio actual.
    std::string directorioBase;
};

// Crea <directorioBase>/<nombre>/ con `latino.yaml`, `fuente/principal.lat`
// (o `fuente/biblioteca.lat` con --lib) y `.gitignore`.
//
// Devuelve 0 si se creó, 1 si el directorio ya existe o falla la E/S y 2 si
// las opciones son inválidas (nombre fuera de `^[a-z][a-z0-9_-]{0,63}$` o
// reservado de Windows, o `--bin` junto con `--lib`). No crea nada cuando
// devuelve 2; si falla a mitad de la creación, elimina el árbol parcial.
int crearPaqueteNuevo(const OpcionesNuevo& opciones);

// Imprime la ayuda completa: los subcomandos del manejador y las opciones de
// la CLI legada. `latino ayuda` la escribe en stdout; los errores de uso, en
// stderr.
void imprimirAyuda(std::ostream& salida);

#endif  // MANEJADOR_PAQUETES_H
