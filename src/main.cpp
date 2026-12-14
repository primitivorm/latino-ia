// main.cpp — capa de CLI de latino.
//
// Desde la fase P1 de input/PLAN_MANEJADOR_PAQUETES.md todo el pipeline de
// compilación vive en driver_compilacion.cpp. Desde P4, este archivo solo
// despacha los subcomandos del manejador de paquetes (`nuevo`, `construir`,
// `ejecutar` desde P7, y `ayuda`) y conserva el parseo de la CLI legada
// (`latino archivo.lat`).

#include <iostream>
#include <string>
#include <vector>

#include "cli_paquetes.h"
#include "driver_compilacion.h"
#include "manejador_paquetes.h"
#include "perfil.h"
#include "repl.h"

static void uso() {
    imprimirAyuda(std::cerr);
}

static void diagnosticoReplSinLlvm() {
    std::cerr
        << "El REPL requiere el backend LLVM, que no esta habilitado en este "
           "build.\n"
        << "Compile con LATINO_LLVM_BACKEND=ON (ver input/PLAN_LLVM.md) o use:\n"
        << "  latino archivo.lat\n"
        << "  latino --ayuda\n";
}

static int manejarRepl(int argc, char** argv) {
    OpcionesRepl opciones;

    for (int i = 2; i < argc; i++) {
        const std::string arg = argv[i];
        if (arg == "--backend") {
            if (i + 1 >= argc) {
                uso();
                return 2;
            }
            opciones.backend = argv[++i];
            if (opciones.backend != "c" && opciones.backend != "llvm") {
                std::cerr << "Backend desconocido: " << opciones.backend
                          << " (use 'c' o 'llvm')\n";
                return 2;
            }
            if (opciones.backend == "c") {
                std::cerr
                    << "El REPL requiere el backend LLVM; --backend c no "
                       "esta disponible.\n";
                return 2;
            }
        } else {
            std::cerr << "La opcion `" << arg
                      << "` no se puede usar con --repl.\n";
            uso();
            return 2;
        }
    }

#ifdef LATINO_CON_LLVM
    return iniciarRepl(opciones);
#else
    (void)opciones;
    diagnosticoReplSinLlvm();
    return 2;
#endif
}

// `latino nuevo <nombre> [--bin|--lib]`, con los flags antes o después del
// nombre. La validación del nombre, del conflicto --bin/--lib y la creación
// del árbol viven en crearPaqueteNuevo(); el parseo de las opciones, en
// cli_paquetes.cpp (compartido con el modo `]` del REPL).
static int manejarNuevo(int argc, char** argv) {
    OpcionesNuevo opciones;
    std::vector<std::string> argumentos;
    for (int i = 2; i < argc; i++) argumentos.push_back(argv[i]);

    const int parseo = parsearOpcionesNuevo(argumentos, &opciones, std::cerr);
    if (parseo != 0) return parseo;
    return crearPaqueteNuevo(opciones);
}

// Opciones compartidas por `construir` y `ejecutar`:
//   [--release | --perfil <depuracion|produccion>]
//   [--backend <c|llvm>] [--runtime <dir>] [--manifiesto <ruta>]
//
// Con `permiteArgumentos`, lo que sigue a `--` se copia tal cual a
// `argumentosPrograma` (`latino ejecutar`). Sin él, `--` y cualquier
// posicional son un error de uso. El parseo vive en cli_paquetes.cpp
// (compartido con el modo `]` del REPL).
static int parsearOpcionesConstruccion(
    int argc, char** argv, const char* comando, bool permiteArgumentos,
    OpcionesConstruir* opciones, std::vector<std::string>* argumentosPrograma) {
    std::vector<std::string> argumentos;
    for (int i = 2; i < argc; i++) argumentos.push_back(argv[i]);
    return parsearOpcionesConstruir(argumentos, comando, permiteArgumentos,
                                    opciones, argumentosPrograma, std::cerr);
}

static int manejarConstruir(int argc, char** argv) {
    OpcionesConstruir opciones;
    std::vector<std::string> sinArgumentos;
    const int parseo = parsearOpcionesConstruccion(
        argc, argv, "construir", false, &opciones, &sinArgumentos);
    if (parseo != 0) return parseo;
    return construirPaquete(opciones);
}

// `latino ejecutar [...] [-- <argumentos del programa>...]`: compila y luego
// ejecuta el artefacto, propagando su código de salida (fase P7).
static int manejarEjecutar(int argc, char** argv) {
    OpcionesConstruir opciones;
    std::vector<std::string> argumentosPrograma;
    const int parseo = parsearOpcionesConstruccion(
        argc, argv, "ejecutar", true, &opciones, &argumentosPrograma);
    if (parseo != 0) return parseo;
    return ejecutarPaquete(opciones, argumentosPrograma);
}

int main(int argc, char** argv) {
    if (argc == 1) {
#ifdef LATINO_CON_LLVM
        return iniciarRepl();
#else
        diagnosticoReplSinLlvm();
        return 2;
#endif
    }

    // D1: despacho determinista sobre argv[1]. Un archivo llamado
    // literalmente `nuevo`/`construir`/`ejecutar` se invoca como ./archivo
    // (mismo compromiso que Cargo con sus subcomandos).
    if (argc >= 2) {
        const std::string comando = argv[1];
        if (comando == "nuevo") {
            return manejarNuevo(argc, argv);
        }
        if (comando == "construir") {
            return manejarConstruir(argc, argv);
        }
        if (comando == "ejecutar") {
            return manejarEjecutar(argc, argv);
        }
        if (comando == "--repl") {
            return manejarRepl(argc, argv);
        }
        if (comando == "ayuda" || comando == "--ayuda" || comando == "-h") {
            imprimirAyuda(std::cout);
            return 0;
        }
    }

    std::string ruta;
    std::string salida;
    std::string runtimeDir;
    std::string backend = backendPorDefecto();
    bool modoAst = false;
    bool soloC = false;
    bool soloIr = false;
    bool modoJit = false;
    bool backendExplicito = false;
    bool capturandoArgumentos = false;
    std::vector<std::string> argumentosPrograma;

    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (capturandoArgumentos) {
            argumentosPrograma.push_back(arg);
        } else if (arg == "--") {
            capturandoArgumentos = true;
        } else if (arg == "--ast") {
            modoAst = true;
        } else if (arg == "--solo-c") {
            soloC = true;
        } else if (arg == "--solo-ir") {
            soloIr = true;
        } else if (arg == "--jit") {
            modoJit = true;
        } else if (arg == "-o") {
            if (i + 1 >= argc) { uso(); return 2; }
            salida = argv[++i];
        } else if (arg == "--runtime") {
            if (i + 1 >= argc) { uso(); return 2; }
            runtimeDir = argv[++i];
        } else if (arg == "--backend") {
            if (i + 1 >= argc) { uso(); return 2; }
            backend = argv[++i];
            backendExplicito = true;
            if (backend != "c" && backend != "llvm") {
                std::cerr << "Backend desconocido: " << backend << " (use 'c' o 'llvm')\n";
                return 2;
            }
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "Opción desconocida: " << arg << std::endl;
            uso();
            return 2;
        } else if (ruta.empty()) {
            ruta = arg;
        } else {
            argumentosPrograma.push_back(arg);
        }
    }

    // --solo-c es exclusivo del backend C (emite el código C intermedio);
    // si el usuario no fijó --backend explícitamente, respetarlo implica usar
    // ese backend en vez del default 'llvm' de la Fase L12.
    if (soloC && !backendExplicito) {
        backend = "c";
    }

    if (ruta.empty()) {
        std::cerr << "Falta el archivo de entrada.\n";
        uso();
        return 2;
    }

    OpcionesCompilacion opciones;
    opciones.rutaFuente = ruta;
    opciones.salida = salida;
    opciones.runtimeDir = runtimeDir;
    opciones.backend = backend;
    // La CLI legada conserva el comportamiento histórico del compilador:
    // optimización 2, sin símbolos, sin pases de IR y sin traducir el perfil
    // a flags de MSVC (ver perfil.h, D5 del plan del manejador).
    opciones.perfil = ajustesLegado();
    opciones.modoAst = modoAst;
    opciones.soloC = soloC;
    opciones.soloIr = soloIr;
    opciones.modoJit = modoJit;
    opciones.argumentosPrograma = std::move(argumentosPrograma);

    return compilarArchivo(opciones);
}
