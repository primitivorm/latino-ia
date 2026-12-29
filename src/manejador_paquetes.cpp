// manejador_paquetes.cpp — ver manejador_paquetes.h
//
// Fase P4 de input/PLAN_MANEJADOR_PAQUETES.md: `latino nuevo` (plantillas
// binaria y biblioteca), validacion del nombre y de los flags, y la ayuda
// nueva. Fase P6: `latino construir`, que descubre el manifiesto, resuelve
// perfil/backend y llama al driver de compilacion en proceso (nunca
// autoinvoca `latino`). Fase P7: `latino ejecutar`, que reutiliza la misma
// resolucion y ejecuta el artefacto con los argumentos que siguen a `--`.

#include "manejador_paquetes.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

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
// Fases P6/P7: `latino construir` y `latino ejecutar`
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

// Todo lo que `construir` y `ejecutar` comparten: manifiesto cargado, rutas,
// backend, perfil efectivo y artefacto. Separarlo permite que ambos
// subcomandos resuelvan igual y que `ejecutar` rechace una biblioteca antes de
// compilar.
struct ProyectoResuelto {
    Manifiesto manifiesto;
    fs::path directorio;
    fs::path fuente;
    fs::path dirDestino;
    fs::path artefacto;
    std::string backend;
    bool biblioteca = false;
    AjustesPerfil ajustes;
    std::vector<std::pair<std::string, std::string>> dependenciasLocales;
};

// Resuelve transitivamente `dependencias` locales declaradas en `latino.yaml`
// (PLAN_IA.md, IA11). Detecta rutas inexistentes, manifiestos faltantes o
// inválidos y ciclos por ruta canónica.
bool resolverDependenciasLocales(
    const Manifiesto& manifiesto,
    std::set<std::string>& enCurso,
    std::set<std::string>& visitadas,
    std::vector<std::pair<std::string, std::string>>* salida,
    std::string* error) {
    std::error_code ec;
    const fs::path baseDir = fs::weakly_canonical(fs::path(manifiesto.directorio), ec);
    const std::string baseCanon = ec ? fs::absolute(fs::path(manifiesto.directorio)).generic_string()
                                     : baseDir.generic_string();
    enCurso.insert(baseCanon);

    for (const DependenciaLocal& dep : manifiesto.dependencias) {
        fs::path rutaDep = fs::path(dep.ruta);
        if (rutaDep.is_relative()) {
            rutaDep = fs::path(manifiesto.directorio) / rutaDep;
        }
        std::error_code ecDep;
        fs::path absDep = fs::weakly_canonical(rutaDep, ecDep);
        if (ecDep || !fs::exists(absDep, ecDep)) {
            *error = "No existe la dependencia local `" + dep.nombre +
                     "` en `" + dep.ruta + "` (resuelta desde `" +
                     manifiesto.directorio + "`).";
            return false;
        }
        fs::path dirDep = absDep;
        fs::path manifiestoDep;
        if (fs::is_directory(absDep, ecDep)) {
            fs::path y1 = absDep / "latino.yaml";
            fs::path y2 = absDep / "latino.yml";
            bool hay1 = fs::is_regular_file(y1, ecDep);
            bool hay2 = fs::is_regular_file(y2, ecDep);
            if (hay1 && hay2) {
                *error = "La dependencia local `" + dep.nombre +
                         "` tiene tanto `latino.yaml` como `latino.yml` en `" +
                         absDep.generic_string() + "`.";
                return false;
            }
            if (!hay1 && !hay2) {
                *error = "La dependencia local `" + dep.nombre +
                         "` no contiene `latino.yaml` en `" +
                         absDep.generic_string() + "`.";
                return false;
            }
            manifiestoDep = hay1 ? y1 : y2;
        } else {
            manifiestoDep = absDep;
            dirDep = absDep.parent_path();
        }

        const std::string depCanon = dirDep.generic_string();
        if (enCurso.count(depCanon)) {
            *error = "Dependencia local circular detectada involucrando `" +
                     dep.nombre + "` (`" + depCanon + "`).";
            return false;
        }

        if (visitadas.count(depCanon)) continue;

        const ResultadoManifiesto cargado = cargarManifiesto(manifiestoDep.string());
        if (!cargado.ok) {
            *error = "Error en el manifiesto de la dependencia local `" +
                     dep.nombre + "`: " + formatearErrorManifiesto(cargado.error);
            return false;
        }
        if (cargado.manifiesto.paquete.nombre != dep.nombre) {
            *error = "El nombre de la dependencia `" + dep.nombre +
                     "` no coincide con `paquete.nombre` (`" +
                     cargado.manifiesto.paquete.nombre + "`) en `" +
                     manifiestoDep.generic_string() + "`.";
            return false;
        }

        if (!resolverDependenciasLocales(cargado.manifiesto, enCurso, visitadas,
                                         salida, error)) {
            return false;
        }
        visitadas.insert(depCanon);
        salida->push_back({dep.nombre, depCanon});
    }

    enCurso.erase(baseCanon);
    return true;
}

// Devuelve 0 si el proyecto quedó resuelto, 1 si falla la E/S y 2 si el
// manifiesto, el perfil o el backend son inválidos. `permitirBiblioteca` es
// false en `ejecutar`: un paquete biblioteca se rechaza aquí, antes de crear
// `destino/` y de compilar.
int resolverProyecto(const OpcionesConstruir& opciones,
                     bool permitirBiblioteca, ProyectoResuelto* proyecto) {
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
    proyecto->manifiesto = cargado.manifiesto;
    proyecto->biblioteca = cargado.manifiesto.objetivo.biblioteca;
    proyecto->directorio = fs::path(cargado.manifiesto.directorio);
    proyecto->fuente =
        proyecto->directorio / cargado.manifiesto.objetivo.entrada;

    if (proyecto->biblioteca && !permitirBiblioteca) {
        std::cerr << "El paquete `" << cargado.manifiesto.paquete.nombre
                  << "` es una biblioteca y no se puede ejecutar.\n"
                     "Usa `latino construir` para verificar la biblioteca.\n";
        return 2;
    }

    proyecto->backend =
        opciones.backend.empty() ? backendPorDefecto() : opciones.backend;
    if (proyecto->backend != "c" && proyecto->backend != "llvm") {
        std::cerr << "Backend desconocido: " << proyecto->backend
                  << " (use 'c' o 'llvm')\n";
        return 2;
    }

    std::error_code errorFs;
    if (!fs::is_regular_file(proyecto->fuente, errorFs)) {
        std::cerr << "No existe el archivo de entrada `"
                  << proyecto->manifiesto.objetivo.entrada << "` del objetivo "
                  << (proyecto->biblioteca ? "biblioteca" : "binario")
                  << " en `" << proyecto->directorio.generic_string() << "`.\n";
        return 2;
    }

    proyecto->dirDestino =
        proyecto->directorio / "destino" / nombrePerfil(opciones.perfil);

    // Un binario se enlaza (`.exe` en Windows); una biblioteca solo produce el
    // artefacto de verificación del pipeline: `.c` en el backend C y `.ll` en
    // el backend LLVM (D7 del plan).
    std::string extension;
    if (proyecto->biblioteca) {
        extension = proyecto->backend == "llvm" ? ".ll" : ".c";
    } else {
#ifdef _WIN32
        extension = ".exe";
#endif
    }
    proyecto->artefacto = proyecto->dirDestino /
                          (proyecto->manifiesto.objetivo.salida + extension);

    // Perfil efectivo: los valores canónicos de `ajustesDePerfil` y, encima,
    // lo que declare el manifiesto (optimización y símbolos). Los pases de IR
    // siguen la tabla del plan: solo producción con optimización > 0.
    AjustesPerfil ajustes = ajustesDePerfil(opciones.perfil);
    const PerfilManifiesto& perfilManifiesto =
        perfilDe(proyecto->manifiesto, opciones.perfil);
    ajustes.optimizacion = perfilManifiesto.optimizacion;
    ajustes.simbolos = perfilManifiesto.simbolos;
    ajustes.pasesIR =
        opciones.perfil == Perfil::Produccion && ajustes.optimizacion > 0;
    ajustes.aplicarPerfil = true;
    proyecto->ajustes = ajustes;

    if (!proyecto->manifiesto.dependencias.empty()) {
        std::set<std::string> enCurso;
        std::set<std::string> visitadas;
        std::string errorDeps;
        if (!resolverDependenciasLocales(proyecto->manifiesto, enCurso,
                                         visitadas,
                                         &proyecto->dependenciasLocales,
                                         &errorDeps)) {
            std::cerr << errorDeps << "\n";
            return 2;
        }
    }
    return 0;
}

// Compila el proyecto ya resuelto y deja el artefacto en `destino/<perfil>/`.
// Devuelve 0 si se generó, 1 si falla la compilación/E/S y 2 si el driver
// reporta un uso inválido; en el fallo elimina el artefacto parcial.
int compilarProyecto(const OpcionesConstruir& opciones,
                     const ProyectoResuelto& proyecto,
                     const DependenciasPaquete& dependencias) {
    std::error_code errorFs;
    fs::create_directories(proyecto.dirDestino, errorFs);
    if (errorFs) {
        std::cerr << "No se pudo crear `" << proyecto.dirDestino.generic_string()
                  << "`: " << errorFs.message() << "\n";
        return 1;
    }

    OpcionesCompilacion compilacion;
    compilacion.rutaFuente = proyecto.fuente.string();
    compilacion.salida = proyecto.artefacto.string();
    compilacion.runtimeDir = opciones.runtimeDir;
    compilacion.backend = proyecto.backend;
    compilacion.perfil = proyecto.ajustes;
    compilacion.soloC = proyecto.biblioteca && proyecto.backend == "c";
    compilacion.soloIr = proyecto.biblioteca && proyecto.backend == "llvm";
    compilacion.rutasDependencias = proyecto.dependenciasLocales;

    std::cerr << (proyecto.biblioteca ? "Verificando biblioteca "
                                      : "Compilando ")
              << proyecto.manifiesto.paquete.nombre << " v"
              << proyecto.manifiesto.paquete.version << " (perfil "
              << nombrePerfil(opciones.perfil) << ", backend "
              << proyecto.backend << ")\n";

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
        fs::remove(proyecto.artefacto, limpieza);
        fs::path pdb = proyecto.artefacto;
        pdb.replace_extension(".pdb");
        fs::remove(pdb, limpieza);
        return codigo == 2 ? 2 : 1;
    }

    std::cerr << (proyecto.biblioteca ? "Artefacto de verificacion: "
                                      : "Artefacto: ")
              << rutaParaMensaje(proyecto.artefacto) << "\n";
    return 0;
}

}  // namespace

int construirPaquete(const OpcionesConstruir& opciones,
                     const DependenciasPaquete& dependencias) {
    ProyectoResuelto proyecto;
    const int resolucion = resolverProyecto(opciones, true, &proyecto);
    if (resolucion != 0) return resolucion;
    return compilarProyecto(opciones, proyecto, dependencias);
}

int ejecutarPaquete(const OpcionesConstruir& opciones,
                    const std::vector<std::string>& argumentosPrograma,
                    const DependenciasPaquete& dependencias) {
    ProyectoResuelto proyecto;
    const int resolucion = resolverProyecto(opciones, false, &proyecto);
    if (resolucion != 0) return resolucion;

    const int compilacion = compilarProyecto(opciones, proyecto, dependencias);
    if (compilacion != 0) return compilacion;

    if (!dependencias.ejecutar) {
        std::cerr << "Error interno: falta la dependencia de ejecucion.\n";
        return 1;
    }

    std::cerr << "Ejecutando " << rutaParaMensaje(proyecto.artefacto) << "\n";
    // El código de salida del programa se propaga tal cual (D9): puede ser 1
    // o 2 sin que eso signifique un error del manejador.
    return dependencias.ejecutar(proyecto.artefacto.string(),
                                 argumentosPrograma);
}

void imprimirAyuda(std::ostream& salida) {
    salida <<
        "Uso: latino [opciones]\n"
        "     latino <archivo.lat> [opciones]\n"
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
        "REPL:\n"
        "  latino (sin argumentos)  inicia el REPL interactivo (o no interactivo si\n"
        "                     stdin no es un terminal); requiere un build con\n"
        "                     LATINO_LLVM_BACKEND=ON\n"
        "  --repl             inicia el REPL explicitamente\n"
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
