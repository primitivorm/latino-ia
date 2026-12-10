// manejador_paquetes.h
//
// Subcomandos del manejador de paquetes de `latino` (ver
// input/PLAN_MANEJADOR_PAQUETES.md). La fase P4 implementó `nuevo`, P5 los
// perfiles, P6 `construir` y P7 `ejecutar`.
//
// Convenciones del plan (D9): los mensajes de progreso, rutas y errores van a
// stderr; stdout queda reservado para el programa del usuario. Códigos de
// salida: 0 éxito, 1 error de compilación/E/S/ejecución, 2 uso incorrecto o
// manifiesto inválido.

#ifndef MANEJADOR_PAQUETES_H
#define MANEJADOR_PAQUETES_H

#include <functional>
#include <ostream>
#include <string>
#include <vector>

#include "driver_compilacion.h"
#include "perfil.h"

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

// Opciones de `latino construir` ya separadas de los argumentos de la CLI.
struct OpcionesConstruir {
    // `--manifiesto`: archivo o directorio. Vacío = buscar `latino.yaml` en el
    // directorio actual y sus padres.
    std::string manifiesto;
    // Perfil resuelto por la CLI (`--release` equivale a produccion).
    Perfil perfil = Perfil::Depuracion;
    // "c" o "llvm". Vacío = backendPorDefecto().
    std::string backend;
    // Carpeta del runtime que se reenvía al driver. Vacío = config.h.
    std::string runtimeDir;
};

// Puntos de extensión del manejador: producción usa el driver real;
// las pruebas unitarias inyectan dobles que registran las opciones recibidas
// sin compilar ni ejecutar nada (sección "Inyección para pruebas" del plan).
struct DependenciasPaquete {
    std::function<int(const OpcionesCompilacion&)> compilar;
    std::function<int(const std::string&, const std::vector<std::string>&)>
        ejecutar;
};

// Dependencias de producción: compilarArchivo() y ejecutarPrograma().
DependenciasPaquete dependenciasReales();

// Crea <directorioBase>/<nombre>/ con `latino.yaml`, `fuente/principal.lat`
// (o `fuente/biblioteca.lat` con --lib) y `.gitignore`.
//
// Devuelve 0 si se creó, 1 si el directorio ya existe o falla la E/S y 2 si
// las opciones son inválidas (nombre fuera de `^[a-z][a-z0-9_-]{0,63}$` o
// reservado de Windows, o `--bin` junto con `--lib`). No crea nada cuando
// devuelve 2; si falla a mitad de la creación, elimina el árbol parcial.
int crearPaqueteNuevo(const OpcionesNuevo& opciones);

// `latino construir`: descubre y carga `latino.yaml`, resuelve perfil y
// backend, crea `destino/<perfil>/` y llama al compilador.
//
// - Un objetivo `binario` produce `destino/<perfil>/<salida>[.exe]`.
// - Un objetivo `biblioteca` solo recorre el pipeline y escribe el artefacto
//   de verificación (`<salida>.c` en el backend C, `<salida>.ll` en LLVM),
//   sin enlazar.
//
// Devuelve 0 si el artefacto se generó, 1 si falla la compilación/E/S (y
// elimina el artefacto parcial de forma best-effort) y 2 si el manifiesto, el
// perfil o el backend son inválidos.
int construirPaquete(
    const OpcionesConstruir& opciones,
    const DependenciasPaquete& dependencias = dependenciasReales());

// `latino ejecutar`: es `construir` seguido de la ejecución del artefacto con
// `argumentosPrograma` (los que van después de `--`). Devuelve el código de
// salida del programa ejecutado tal cual; 1 si falla la compilación/E/S y 2
// si el manifiesto, el perfil o el backend son inválidos.
//
// Un objetivo `biblioteca` no se puede ejecutar: se rechaza con rc=2 y un
// mensaje que sugiere `latino construir`, antes de compilar y sin crear
// `destino/`.
int ejecutarPaquete(
    const OpcionesConstruir& opciones,
    const std::vector<std::string>& argumentosPrograma,
    const DependenciasPaquete& dependencias = dependenciasReales());

// Imprime la ayuda completa: los subcomandos del manejador y las opciones de
// la CLI legada. `latino ayuda` la escribe en stdout; los errores de uso, en
// stderr.
void imprimirAyuda(std::ostream& salida);

#endif  // MANEJADOR_PAQUETES_H
