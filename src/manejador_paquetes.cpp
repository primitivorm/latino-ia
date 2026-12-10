// manejador_paquetes.cpp — ver manejador_paquetes.h
//
// Fase P4 de input/PLAN_MANEJADOR_PAQUETES.md: `latino nuevo` (plantillas
// binaria y biblioteca), validacion del nombre y de los flags, y la ayuda
// nueva. Fase P6: `latino construir`, que descubre el manifiesto, resuelve
// perfil/backend y llama al driver de compilacion en proceso (nunca
// autoinvoca `latino`).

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

// ---------------------------------------------------------------------------
// Fase P6: `latino construir`
// ---------------------------------------------------------------------------

namespace {

// Ruta tal como se muestra al usuario: relativa al directorio actual cuando
// es posible (el ejemplo del plan usa `destino/depuracion/...`), con
// separadores `/` para que el mensaje sea igual en Windows y Unix.
std::string rutaParaMensaje(const fs::path& ruta) {
    std::error_code error;
    const fs::path relativa = fs::relative(ruta, fs::current_path(), error);
    if (!error && !relativa.empty()) return relativa.generic_string();
    return ruta.generic_string();
}

// `--manifiesto <ruta>` omite la búsqueda: un archivo se usa tal cual y un
// directorio debe contener `latino.yaml` (o `latino.yml`). Sin la bandera, se
// busca desde el directorio actual hacia arriba, como `buscarManifiesto`.
bool descubrirManifiesto(const std::string& pedido, fs::path* ruta,
                         std::string* error) {
    if (pedido.empty()) {
        const ResultadoBusquedaManifiesto busqueda =
            buscarManifiesto(fs::current_path().string());
        if (!busqueda.ok) {
            *error = formatearErrorManifiesto(busqueda.error);
            return false;
        }
        *ruta = busqueda.ruta;
        return true;
    }

    std::error_code errorFs;
    const fs::path objetivo = fs::absolute(fs::path(pedido), errorFs);
    if (errorFs) {
        *error = "No se pudo resolver `" + pedido + "`: " + errorFs.message();
        return false;
    }

    if (fs::is_directory(objetivo, errorFs)) {
        const fs::path yaml = objetivo / "latino.yaml";
        const fs::path yml = objetivo / "latino.yml";
        const bool hayYaml = fs::is_regular_file(yaml, errorFs);
        const bool hayYml = fs::is_regular_file(yml, errorFs);
        if (hayYaml && hayYml) {
            *error = "Hay `latino.yaml` y `latino.yml` en `" +
                     objetivo.generic_string() + "`; deja solo uno.";
            return false;
        }
        if (!hayYaml && !hayYml) {
            *error = "No hay `latino.yaml` en `" + objetivo.generic_string() +
                     "`.";
            return false;
        }
        *ruta = hayYaml ? yaml : yml;
        return true;
    }

    if (fs::is_regular_file(objetivo, errorFs)) {
        *ruta = objetivo;
        return true;
    }

    *error = "No existe el manifiesto `" + pedido + "`.";
    return false;
}

}  // namespace

int construirPaquete(const OpcionesConstruir& opciones,
                     const DependenciasPaquete& dependencias) {
    fs::path rutaManifiesto;
    std::string error;
    if (!descubrirManifiesto(opciones.manifiesto, &rutaManifiesto, &error)) {
        std::cerr << error << "\n";
        return 2;
    }

    const ResultadoManifiesto cargado = cargarManifiesto(rutaManifiesto.string());
    if (!cargado.ok) {
        std::cerr << formatearErrorManifiesto(cargado.error) << "\n";
        return 2;
    }
    const Manifiesto& manifiesto = cargado.manifiesto;

    const std::string backend =
        opciones.backend.empty() ? backendPorDefecto() : opciones.backend;
    if (backend != "c" && backend != "llvm") {
        std::cerr << "Backend desconocido: " << backend
                  << " (use 'c' o 'llvm')\n";
        return 2;
    }

    const bool biblioteca = manifiesto.objetivo.biblioteca;
    const fs::path directorio = fs::path(manifiesto.directorio);
    const fs::path fuente = directorio / manifiesto.objetivo.entrada;

    std::error_code errorFs;
    if (!fs::is_regular_file(fuente, errorFs)) {
        std::cerr << "No existe el archivo de entrada `"
                  << manifiesto.objetivo.entrada << "` del objetivo "
                  << (biblioteca ? "biblioteca" : "binario") << " en `"
                  << directorio.generic_string() << "`.\n";
        return 2;
    }

    const fs::path dirDestino =
        directorio / "destino" / nombrePerfil(opciones.perfil);
    fs::create_directories(dirDestino, errorFs);
    if (errorFs) {
        std::cerr << "No se pudo crear `" << dirDestino.generic_string()
                  << "`: " << errorFs.message() << "\n";
        return 1;
    }

    // Un binario se enlaza (`.exe` en Windows); una biblioteca solo produce el
    // artefacto de verificación del pipeline: `.c` en el backend C y `.ll` en
    // el backend LLVM (D7 del plan).
    std::string extension;
    if (biblioteca) {
        extension = backend == "llvm" ? ".ll" : ".c";
    } else {
#ifdef _WIN32
        extension = ".exe";
#endif
    }
    const fs::path artefacto =
        dirDestino / (manifiesto.objetivo.salida + extension);

    // Perfil efectivo: los valores canónicos de `ajustesDePerfil` y, encima,
    // lo que declare el manifiesto (optimización y símbolos). Los pases de IR
    // siguen la tabla del plan: solo producción con optimización > 0.
    AjustesPerfil ajustes = ajustesDePerfil(opciones.perfil);
    const PerfilManifiesto& perfilManifiesto =
        perfilDe(manifiesto, opciones.perfil);
    ajustes.optimizacion = perfilManifiesto.optimizacion;
    ajustes.simbolos = perfilManifiesto.simbolos;
    ajustes.pasesIR =
        opciones.perfil == Perfil::Produccion && ajustes.optimizacion > 0;
    ajustes.aplicarPerfil = true;

    OpcionesCompilacion compilacion;
    compilacion.rutaFuente = fuente.string();
    compilacion.salida = artefacto.string();
    compilacion.runtimeDir = opciones.runtimeDir;
    compilacion.backend = backend;
    compilacion.perfil = ajustes;
    compilacion.soloC = biblioteca && backend == "c";
    compilacion.soloIr = biblioteca && backend == "llvm";

    std::cerr << (biblioteca ? "Verificando biblioteca " : "Compilando ")
              << manifiesto.paquete.nombre << " v" << manifiesto.paquete.version
              << " (perfil " << nombrePerfil(opciones.perfil) << ", backend "
              << backend << ")\n";

    if (!dependencias.compilar) {
        std::cerr << "Error interno: falta la dependencia de compilacion.\n";
        return 1;
    }

    const int codigo = dependencias.compilar(compilacion);
    if (codigo != 0) {
        // Limpieza best-effort del artefacto parcial: un fallo no debe dejar
        // un ejecutable o un `.c`/`.ll` a medias que parezca un build válido.
        // El `.pdb` de MSVC (símbolos del perfil depuracion) se deriva del
        // mismo nombre.
        std::error_code limpieza;
        fs::remove(artefacto, limpieza);
        fs::path pdb = artefacto;
        pdb.replace_extension(".pdb");
        fs::remove(pdb, limpieza);
        return codigo == 2 ? 2 : 1;
    }

    std::cerr << (biblioteca ? "Artefacto de verificacion: " : "Artefacto: ")
              << rutaParaMensaje(artefacto) << "\n";
    return 0;
}

void imprimirAyuda(std::ostream& salida) {
    salida <<
        "Uso: latino <archivo.lat> [opciones]\n"
        "     latino nuevo <nombre> [--bin|--lib]\n"
        "     latino construir [--release | --perfil <depuracion|produccion>]\n"
        "                      [--backend <c|llvm>] [--runtime <dir>] [--manifiesto <ruta>]\n"
        "     latino ejecutar  [--release | --perfil <depuracion|produccion>]\n"
        "                      [--backend <c|llvm>] [--runtime <dir>] [--manifiesto <ruta>] [-- <args>...]\n"
        "     latino ayuda\n"
        "\n"
        "Subcomandos del manejador de paquetes:\n"
        "  nuevo <nombre>     crea ./<nombre>/ con latino.yaml, fuente/ y .gitignore\n"
        "                     (--bin, predeterminado, o --lib para una biblioteca)\n"
        "  construir          compila el paquete del directorio actual o de sus padres\n"
        "                     (--release usa el perfil produccion; --manifiesto apunta\n"
        "                     a otro proyecto) y deja el artefacto en destino/<perfil>/\n"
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
