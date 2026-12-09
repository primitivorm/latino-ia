// manejador_paquetes.cpp — ver manejador_paquetes.h
//
// Fase P4 de input/PLAN_MANEJADOR_PAQUETES.md: `latino nuevo` (plantillas
// binaria y biblioteca), validacion del nombre y de los flags, y la ayuda
// nueva. No vuelve a lanzar `latino` como proceso hijo: la creacion del
// arbol es puramente de archivos.

#include "manejador_paquetes.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <system_error>

#include "manifiesto.h"

namespace fs = std::filesystem;

namespace {

const char* kGitignore = "destino/\n";

const char* kFuenteBinario =
    "funcion principal()\n"
    "    escribir(\"Hola, mundo\")\n"
    "fin\n";

const char* kFuenteBiblioteca =
    "exportar funcion saludar(nombre)\n"
    "    retornar \"Hola, \" .. nombre\n"
    "fin\n";

// Plantilla del manifiesto generado por `latino nuevo` (sección
// "Estructura generada por `latino nuevo`" del plan). El comentario y las
// claves van en español; los valores son mínimos y válidos para P3.
std::string plantillaManifiesto(const std::string& nombre, bool biblioteca) {
    std::string texto;
    texto +=
        "# Manifiesto del paquete (subconjunto estricto de YAML, claves en "
        "español).\n";
    texto += "paquete:\n";
    texto += "  nombre: " + nombre + "\n";
    texto += "  version: 0.1.0\n";
    texto += "\n";
    texto += "objetivo:\n";
    texto += biblioteca ? "  tipo: biblioteca\n" : "  tipo: binario\n";
    texto += biblioteca ? "  entrada: fuente/biblioteca.lat\n"
                        : "  entrada: fuente/principal.lat\n";
    return texto;
}

bool escribirArchivo(const fs::path& ruta, const std::string& contenido,
                     std::string* motivo) {
    std::ofstream archivo(ruta, std::ios::binary);
    if (!archivo) {
        *motivo = "no se pudo abrir para escritura";
        return false;
    }
    archivo << contenido;
    if (!archivo.good()) {
        *motivo = "no se pudo escribir el contenido";
        return false;
    }
    return true;
}

void eliminarArbolParcial(const fs::path& destino) {
    std::error_code error;
    fs::remove_all(destino, error);
}

}  // namespace

int crearPaqueteNuevo(const OpcionesNuevo& opciones) {
    if (opciones.pedirBin && opciones.pedirLib) {
        std::cerr << "Opciones incompatibles: --bin y --lib no pueden usarse "
                     "juntos.\n"
                     "Uso: latino nuevo <nombre> [--bin|--lib]\n";
        return 2;
    }

    if (opciones.nombre.empty()) {
        std::cerr << "Falta el nombre del paquete.\n"
                     "Uso: latino nuevo <nombre> [--bin|--lib]\n";
        return 2;
    }

    if (!nombrePaqueteValido(opciones.nombre)) {
        std::cerr << "Nombre de paquete invalido: `" << opciones.nombre
                  << "`.\n"
                     "Debe cumplir ^[a-z][a-z0-9_-]{0,63}$ y no ser un nombre "
                     "reservado de Windows.\n";
        return 2;
    }

    const bool biblioteca = opciones.pedirLib;
    const fs::path base = opciones.directorioBase.empty()
                              ? fs::current_path()
                              : fs::path(opciones.directorioBase);
    const fs::path destino = base / opciones.nombre;

    std::error_code error;
    const bool existe = fs::exists(destino, error);
    if (error) {
        std::cerr << "No se pudo comprobar `" << destino.string()
                  << "`: " << error.message() << "\n";
        return 1;
    }
    if (existe) {
        std::cerr << "El directorio `" << opciones.nombre
                  << "` ya existe; elige otro nombre o elimina ese "
                     "directorio.\n";
        return 1;
    }

    std::cerr << "Creando paquete " << (biblioteca ? "biblioteca" : "binario")
              << " `" << opciones.nombre << "`\n";

    fs::create_directories(destino / "fuente", error);
    if (error) {
        std::cerr << "No se pudo crear `" << (destino / "fuente").string()
                  << "`: " << error.message() << "\n";
        eliminarArbolParcial(destino);
        return 1;
    }

    const auto escribir = [&](const fs::path& ruta,
                              const std::string& contenido,
                              const std::string& relativa) -> bool {
        std::string motivo;
        if (!escribirArchivo(ruta, contenido, &motivo)) {
            std::cerr << "No se pudo crear `" << relativa << "`: " << motivo
                      << "\n";
            return false;
        }
        std::cerr << "  creado " << relativa << "\n";
        return true;
    };

    bool ok = escribir(destino / "latino.yaml",
                       plantillaManifiesto(opciones.nombre, biblioteca),
                       "latino.yaml");
    if (ok) {
        const std::string archivoFuente =
            biblioteca ? "fuente/biblioteca.lat" : "fuente/principal.lat";
        ok = escribir(destino / "fuente" /
                          (biblioteca ? "biblioteca.lat" : "principal.lat"),
                      biblioteca ? kFuenteBiblioteca : kFuenteBinario,
                      archivoFuente);
    }
    if (ok) {
        ok = escribir(destino / ".gitignore", kGitignore, ".gitignore");
    }

    if (!ok) {
        eliminarArbolParcial(destino);
        return 1;
    }

    return 0;
}

void imprimirAyuda(std::ostream& salida) {
    salida <<
        "Uso: latino <archivo.lat> [opciones]\n"
        "     latino nuevo <nombre> [--bin|--lib]\n"
        "     latino construir [--release] [--backend <c|llvm>] [--manifiesto <ruta>]\n"
        "     latino ejecutar  [--release] [--backend <c|llvm>] [--manifiesto <ruta>] [-- <args>...]\n"
        "     latino ayuda\n"
        "\n"
        "Subcomandos del manejador de paquetes:\n"
        "  nuevo <nombre>     crea ./<nombre>/ con latino.yaml, fuente/ y .gitignore\n"
        "                     (--bin, predeterminado, o --lib para una biblioteca)\n"
        "  construir          compila el paquete del directorio actual o de sus padres\n"
        "                     (--release usa el perfil produccion)\n"
        "  ejecutar           compila y ejecuta el paquete; los argumentos del programa\n"
        "                     van despues de --\n"
        "  ayuda              muestra esta ayuda\n"
        "\n"
        "Opciones de la CLI legada:\n"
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
