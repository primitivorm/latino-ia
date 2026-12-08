// main.cpp — capa de CLI de latino.
//
// Desde la fase P1 de input/PLAN_MANEJADOR_PAQUETES.md este archivo solo
// interpreta los argumentos de la CLI legada; todo el pipeline de
// compilación vive en driver_compilacion.cpp. El despacho de los
// subcomandos del manejador de paquetes se agrega en fases posteriores.

#include <iostream>
#include <string>
#include <vector>

#include "driver_compilacion.h"

static void uso() {
    std::cerr <<
        "Uso: latino <archivo.lat> [opciones]\n"
        "  (por defecto)      compila el programa a un ejecutable\n"
        "  [args...]          si define principal/inicio, ejecuta el programa y pasa estos argumentos\n"
        "  --                 termina las opciones; permite argumentos que empiezan con '-'\n"
        "  -o <ruta>          ruta de salida (ejecutable, o el .c/.ll con --solo-c/--solo-ir).\n"
        "                     Con -o se solo compila, no se ejecuta el programa;\n"
        "                     invoque el .exe generado por su cuenta con sus argumentos.\n"
        "  --solo-c           emite el código C (a -o si se indica, si no a stdout)\n"
        "  --solo-ir          emite el IR de LLVM textual (--backend llvm; a -o si se\n"
        "                     indica, si no a stdout), sin compilar\n"
        "  --ast              vuelca el AST (depuración)\n"
        "  --runtime <dir>    carpeta del runtime (latino.h/latino.c)\n"
        "  --backend <c|llvm> backend de generación de código (por defecto: llvm\n"
        "                     si el build lo incluye, si no c; ver Fase L12 de\n"
        "                     input/PLAN_LLVM.md). 'llvm' requiere un build con\n"
        "                     LATINO_LLVM_BACKEND\n"
        "  --jit              ejecuta el programa directamente en memoria (solo\n"
        "                     con --backend llvm), sin generar ningún .obj/.exe\n"
        "                     intermedio en disco -- ignora -o\n";
}

int main(int argc, char** argv) {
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
    // optimización 2, sin símbolos y sin pases de IR (ver perfil.h).
    opciones.perfil = AjustesPerfil{};
    opciones.modoAst = modoAst;
    opciones.soloC = soloC;
    opciones.soloIr = soloIr;
    opciones.modoJit = modoJit;
    opciones.argumentosPrograma = std::move(argumentosPrograma);

    return compilarArchivo(opciones);
}
