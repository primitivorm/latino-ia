// test_manejador_paquetes.cpp
//
// Pruebas unitarias del manejador de paquetes (input/PLAN_MANEJADOR_PAQUETES.md,
// fase P4): `latino nuevo` en sus dos plantillas, nombres invalidos y
// reservados, conflicto --bin/--lib, directorio existente y compatibilidad del
// manifiesto generado con el esquema de P3. La fase P6 agrega `construir` con
// dependencias inyectadas: se verifica la ruta del artefacto, el perfil
// efectivo, el backend y la limpieza del artefacto parcial, sin invocar al
// compilador real. La fase P7 agrega `ejecutar`: compila, ejecuta el artefacto
// con los argumentos recibidos y propaga el código de salida, sin procesos
// reales.

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "manejador_paquetes.h"
#include "manifiesto.h"
#include "perfil.h"

namespace fs = std::filesystem;

// El target de pruebas no enlaza driver_compilacion.cpp (el manejador recibe
// sus dependencias inyectadas); `construirPaquete` solo necesita el backend
// predeterminado del build para resolver el artefacto.
std::string backendPorDefecto() { return "c"; }

static int g_fallos = 0;
static int g_checks = 0;

#define CHECK(cond, msg)                                                        \
    do {                                                                        \
        ++g_checks;                                                             \
        if (!(cond)) {                                                          \
            ++g_fallos;                                                         \
            std::cerr << "  FALLO [linea " << __LINE__ << "]: " << msg << "\n"; \
        }                                                                       \
    } while (0)

struct DirectorioTemporal {
    fs::path ruta;

    DirectorioTemporal() {
        const auto sello =
            std::chrono::steady_clock::now().time_since_epoch().count();
        ruta = fs::temp_directory_path() /
               ("latino_test_manejador_" + std::to_string(sello));
        std::error_code error;
        fs::remove_all(ruta, error);
        fs::create_directories(ruta, error);
    }

    ~DirectorioTemporal() {
        std::error_code error;
        fs::remove_all(ruta, error);
    }
};

static std::string leerArchivo(const fs::path& ruta) {
    std::ifstream archivo(ruta, std::ios::binary);
    std::ostringstream contenido;
    contenido << archivo.rdbuf();
    return contenido.str();
}

static bool escribirArchivo(const fs::path& ruta, const std::string& contenido) {
    std::ofstream salida(ruta, std::ios::binary);
    salida << contenido;
    return salida.good();
}

static std::string manifiestoBinarioEsperado(const std::string& nombre) {
    return "# Manifiesto del paquete (subconjunto estricto de YAML, claves en "
           "español).\n"
           "paquete:\n"
           "  nombre: " +
           nombre +
           "\n"
           "  version: 0.1.0\n"
           "\n"
           "objetivo:\n"
           "  tipo: binario\n"
           "  entrada: fuente/principal.lat\n";
}

static std::string manifiestoBibliotecaEsperado(const std::string& nombre) {
    return "# Manifiesto del paquete (subconjunto estricto de YAML, claves en "
           "español).\n"
           "paquete:\n"
           "  nombre: " +
           nombre +
           "\n"
           "  version: 0.1.0\n"
           "\n"
           "objetivo:\n"
           "  tipo: biblioteca\n"
           "  entrada: fuente/biblioteca.lat\n";
}

static const char* kPrincipalEsperado =
    "funcion principal()\n"
    "    escribir(\"Hola, mundo\")\n"
    "fin\n";

static const char* kBibliotecaEsperada =
    "exportar funcion saludar(nombre)\n"
    "    retornar \"Hola, \" .. nombre\n"
    "fin\n";

// Verifica que el manifiesto generado sea valido para el esquema de P3.
static void comprobarManifiesto(const fs::path& proyecto, const char* nombre,
                                bool biblioteca) {
    ResultadoManifiesto resultado =
        cargarManifiesto((proyecto / "latino.yaml").string());
    ++g_checks;
    if (!resultado.ok) {
        ++g_fallos;
        std::cerr << "  FALLO [" << nombre
                  << "]: el latino.yaml generado no es valido: "
                  << formatearErrorManifiesto(resultado.error) << "\n";
        return;
    }
    const Manifiesto& m = resultado.manifiesto;
    CHECK(m.paquete.nombre == nombre, "paquete.nombre mal generado");
    CHECK(m.paquete.version == "0.1.0", "paquete.version mal generada");
    CHECK(m.objetivo.biblioteca == biblioteca, "objetivo.tipo mal generado");
    CHECK(m.objetivo.entrada ==
              (biblioteca ? "fuente/biblioteca.lat" : "fuente/principal.lat"),
          "objetivo.entrada mal generada");
    CHECK(m.objetivo.salida == nombre, "objetivo.salida mal derivada");
}

// ---------------------------------------------------------------------------

static void prueba_nuevo_binario() {
    DirectorioTemporal temporal;

    OpcionesNuevo opciones;
    opciones.nombre = "hola_mundo";
    opciones.directorioBase = temporal.ruta.string();

    CHECK(crearPaqueteNuevo(opciones) == 0, "nuevo binario deberia tener exito");

    const fs::path proyecto = temporal.ruta / "hola_mundo";
    CHECK(fs::is_directory(proyecto), "deberia existir el directorio del paquete");
    CHECK(fs::is_directory(proyecto / "fuente"),
          "deberia existir el directorio fuente/");

    CHECK(leerArchivo(proyecto / "latino.yaml") ==
              manifiestoBinarioEsperado("hola_mundo"),
          "latino.yaml binario no coincide con la plantilla del plan");
    CHECK(leerArchivo(proyecto / "fuente" / "principal.lat") ==
              kPrincipalEsperado,
          "fuente/principal.lat no coincide con la plantilla del plan");
    CHECK(leerArchivo(proyecto / ".gitignore") == "destino/\n",
          ".gitignore deberia ignorar destino/");
    CHECK(!fs::exists(proyecto / "fuente" / "biblioteca.lat"),
          "un binario no deberia generar biblioteca.lat");

    comprobarManifiesto(proyecto, "hola_mundo", false);
}

static void prueba_nuevo_biblioteca() {
    DirectorioTemporal temporal;

    OpcionesNuevo opciones;
    opciones.nombre = "utilidades";
    opciones.pedirLib = true;
    opciones.directorioBase = temporal.ruta.string();

    CHECK(crearPaqueteNuevo(opciones) == 0,
          "nuevo --lib deberia tener exito");

    const fs::path proyecto = temporal.ruta / "utilidades";
    CHECK(leerArchivo(proyecto / "latino.yaml") ==
              manifiestoBibliotecaEsperado("utilidades"),
          "latino.yaml de biblioteca no coincide con la plantilla del plan");
    CHECK(leerArchivo(proyecto / "fuente" / "biblioteca.lat") ==
              kBibliotecaEsperada,
          "fuente/biblioteca.lat no coincide con la plantilla del plan");
    CHECK(leerArchivo(proyecto / ".gitignore") == "destino/\n",
          ".gitignore deberia ignorar destino/");
    CHECK(!fs::exists(proyecto / "fuente" / "principal.lat"),
          "una biblioteca no deberia generar principal.lat");

    comprobarManifiesto(proyecto, "utilidades", true);
}

static void prueba_conflicto_bin_lib() {
    DirectorioTemporal temporal;

    OpcionesNuevo opciones;
    opciones.nombre = "conflicto";
    opciones.pedirBin = true;
    opciones.pedirLib = true;
    opciones.directorioBase = temporal.ruta.string();

    CHECK(crearPaqueteNuevo(opciones) == 2,
          "--bin con --lib deberia ser un error de uso (rc=2)");
    CHECK(!fs::exists(temporal.ruta / "conflicto"),
          "un conflicto de opciones no deberia crear el directorio");
}

static void prueba_directorio_existente() {
    DirectorioTemporal temporal;

    const fs::path existente = temporal.ruta / "existente";
    fs::create_directories(existente);
    CHECK(escribirArchivo(existente / "latino.yaml", "MIO\n"),
          "no se pudo preparar el directorio existente");

    OpcionesNuevo opciones;
    opciones.nombre = "existente";
    opciones.directorioBase = temporal.ruta.string();

    CHECK(crearPaqueteNuevo(opciones) == 1,
          "un directorio existente deberia fallar con rc=1");
    CHECK(leerArchivo(existente / "latino.yaml") == "MIO\n",
          "no deberia sobrescribir nada de un directorio existente");
    CHECK(!fs::exists(existente / "fuente"),
          "no deberia crear fuente/ dentro de un directorio existente");
}

static void prueba_nombres_invalidos() {
    DirectorioTemporal temporal;

    const std::vector<std::string> invalidos = {
        "",          "Hola",        "1hola",     "_hola",
        "-hola",     "hola mundo",  "hola.mundo", "hola/otro",
        "hola\\otro", "hola.",      "hola ",     "con",
        "CON",       "prn",         "aux",       "nul",
        "com1",      "COM9",        "lpt1",      "lpt9",
        "a" + std::string(64, 'b'),
    };

    for (const std::string& nombre : invalidos) {
        OpcionesNuevo opciones;
        opciones.nombre = nombre;
        opciones.directorioBase = temporal.ruta.string();

        ++g_checks;
        if (crearPaqueteNuevo(opciones) != 2) {
            ++g_fallos;
            std::cerr << "  FALLO: el nombre '" << nombre
                      << "' deberia rechazarse con rc=2\n";
        }
    }

    // Ningun nombre invalido debe dejar rastro en disco.
    std::size_t entradas = 0;
    std::error_code error;
    for (const auto& entrada : fs::directory_iterator(temporal.ruta, error)) {
        (void)entrada;
        ++entradas;
    }
    CHECK(!error, "no se pudo listar el directorio temporal");
    CHECK(entradas == 0, "los nombres invalidos no deberian crear archivos");
}

static void prueba_nombres_validos() {
    DirectorioTemporal temporal;

    const std::vector<std::string> validos = {
        "a",
        "hola_mundo",
        "paquete-1",
        "a" + std::string(63, 'b'),  // 64 caracteres: el maximo permitido
    };

    for (const std::string& nombre : validos) {
        const fs::path base = temporal.ruta / ("caso_" + nombre.substr(0, 4));
        std::error_code error;
        fs::create_directories(base, error);
        CHECK(!error, "no se pudo preparar el subdirectorio del caso");

        OpcionesNuevo opciones;
        opciones.nombre = nombre;
        opciones.directorioBase = base.string();

        ++g_checks;
        if (crearPaqueteNuevo(opciones) != 0) {
            ++g_fallos;
            std::cerr << "  FALLO: el nombre '" << nombre
                      << "' deberia ser valido\n";
            continue;
        }
        CHECK(fs::exists(base / nombre / "latino.yaml"),
              "el paquete valido deberia tener latino.yaml");
    }
}

static void prueba_bin_explicito() {
    DirectorioTemporal temporal;

    // --bin explicito se comporta igual que el valor predeterminado.
    OpcionesNuevo opciones;
    opciones.nombre = "explicito";
    opciones.pedirBin = true;
    opciones.directorioBase = temporal.ruta.string();

    CHECK(crearPaqueteNuevo(opciones) == 0, "--bin explicito deberia tener exito");
    CHECK(fs::exists(temporal.ruta / "explicito" / "fuente" / "principal.lat"),
          "--bin deberia generar principal.lat");
}

static void prueba_ayuda() {
    std::ostringstream salida;
    imprimirAyuda(salida);
    const std::string texto = salida.str();
    CHECK(texto.find("latino (sin argumentos)") != std::string::npos,
          "la ayuda debe documentar el REPL sin argumentos");
    CHECK(texto.find("latino nuevo") != std::string::npos,
          "la ayuda deberia documentar `latino nuevo`");
    CHECK(texto.find("latino construir") != std::string::npos,
          "la ayuda deberia documentar `latino construir`");
    CHECK(texto.find("latino ejecutar") != std::string::npos,
          "la ayuda deberia documentar `latino ejecutar`");
    CHECK(texto.find("latino ayuda") != std::string::npos,
          "la ayuda deberia documentarse a si misma");
    CHECK(texto.find("<archivo.lat>") != std::string::npos,
          "la ayuda deberia conservar la CLI legada");
}

// ---------------------------------------------------------------------------
// Fase P6: `latino construir` con dependencias inyectadas
// ---------------------------------------------------------------------------

static std::string sufijoEjecutable() {
#ifdef _WIN32
    return ".exe";
#else
    return "";
#endif
}

static bool terminaCon(const std::string& texto, const std::string& sufijo) {
    return texto.size() >= sufijo.size() &&
           texto.compare(texto.size() - sufijo.size(), sufijo.size(), sufijo) ==
               0;
}

// Conserva el directorio actual y lo restaura al salir del ámbito; en Windows
// un directorio temporal no se puede borrar mientras sea el cwd.
struct DirectorioActual {
    fs::path anterior = fs::current_path();

    explicit DirectorioActual(const fs::path& nuevo) {
        std::error_code error;
        fs::current_path(nuevo, error);
    }

    ~DirectorioActual() {
        std::error_code error;
        fs::current_path(anterior, error);
    }
};

// Doble del compilador: registra las opciones y, si se pide, deja un artefacto
// parcial en la ruta de salida (para probar la limpieza). Desde P7 también
// registra las ejecuciones para comprobar `ejecutarPaquete` sin procesos.
struct CompilacionFalsa {
    std::vector<OpcionesCompilacion> llamadas;
    std::vector<std::string> ejecutables;
    std::vector<std::vector<std::string>> argumentos;
    int resultado = 0;
    int resultadoEjecucion = 0;
    bool escribirArtefacto = false;

    DependenciasPaquete dependencias() {
        DependenciasPaquete deps;
        deps.compilar = [this](const OpcionesCompilacion& opciones) {
            llamadas.push_back(opciones);
            if (escribirArtefacto && !opciones.salida.empty()) {
                std::ofstream archivo(opciones.salida, std::ios::binary);
                archivo << "parcial\n";
                fs::path pdb = opciones.salida;
                pdb.replace_extension(".pdb");
                std::ofstream archivoPdb(pdb, std::ios::binary);
                archivoPdb << "parcial\n";
            }
            return resultado;
        };
        deps.ejecutar = [this](const std::string& ejecutable,
                               const std::vector<std::string>& args) {
            ejecutables.push_back(ejecutable);
            argumentos.push_back(args);
            return resultadoEjecucion;
        };
        return deps;
    }
};

static std::string manifiestoSimple(const std::string& nombre, bool biblioteca,
                                    const std::string& salida = "") {
    std::string texto =
        "paquete:\n"
        "  nombre: " +
        nombre +
        "\n"
        "  version: 0.1.0\n"
        "\n"
        "objetivo:\n"
        "  tipo: " +
        std::string(biblioteca ? "biblioteca" : "binario") +
        "\n"
        "  entrada: fuente/" +
        std::string(biblioteca ? "biblioteca.lat" : "principal.lat") + "\n";
    if (!salida.empty()) texto += "  salida: " + salida + "\n";
    return texto;
}

static fs::path crearProyectoSimple(const fs::path& base,
                                    const std::string& nombre,
                                    bool biblioteca,
                                    const std::string& manifiesto = "") {
    const fs::path proyecto = base / nombre;
    std::error_code error;
    fs::create_directories(proyecto / "fuente", error);
    escribirArchivo(proyecto / "latino.yaml",
                    manifiesto.empty() ? manifiestoSimple(nombre, biblioteca)
                                       : manifiesto);
    escribirArchivo(proyecto / "fuente" /
                        (biblioteca ? "biblioteca.lat" : "principal.lat"),
                    biblioteca ? kBibliotecaEsperada : kPrincipalEsperado);
    return proyecto;
}

static void prueba_construir_binario_depuracion() {
    DirectorioTemporal temporal;
    const fs::path proyecto = crearProyectoSimple(temporal.ruta, "hola_build", false);

    DirectorioActual cwd(proyecto);
    CompilacionFalsa falsa;
    falsa.escribirArtefacto = true;

    const int rc = construirPaquete(OpcionesConstruir{}, falsa.dependencias());

    CHECK(rc == 0, "construir de un binario deberia tener exito (rc=" << rc << ")");
    CHECK(falsa.llamadas.size() == 1, "construir deberia compilar una vez");
    if (falsa.llamadas.size() == 1) {
        const OpcionesCompilacion& opciones = falsa.llamadas.front();
        CHECK(terminaCon(fs::path(opciones.rutaFuente).generic_string(),
                         "fuente/principal.lat"),
              "la entrada deberia ser fuente/principal.lat: " << opciones.rutaFuente);
        CHECK(terminaCon(fs::path(opciones.salida).generic_string(),
                         "destino/depuracion/hola_build" + sufijoEjecutable()),
              "el artefacto deberia ir a destino/depuracion: " << opciones.salida);
        CHECK(opciones.backend == backendPorDefecto(),
              "sin --backend deberia usarse el predeterminado del build");
        CHECK(!opciones.soloC && !opciones.soloIr,
              "un binario no usa los modos de solo generacion");
        CHECK(!opciones.modoAst && !opciones.modoJit,
              "construir no activa --ast ni --jit");
        CHECK(opciones.perfil.aplicarPerfil,
              "el perfil del manejador debe aplicarse (no es modo legado)");
        CHECK(opciones.perfil.optimizacion == 0,
              "depuracion deberia usar optimizacion 0");
        CHECK(opciones.perfil.simbolos, "depuracion deberia conservar simbolos");
        CHECK(!opciones.perfil.pasesIR,
              "depuracion no deberia aplicar pases de IR");
        CHECK(fs::is_regular_file(opciones.salida),
              "el artefacto deberia existir tras un construir exitoso");
    }
    CHECK(fs::is_directory(proyecto / "destino" / "depuracion"),
          "deberia crearse destino/depuracion/");
}

static void prueba_construir_produccion() {
    DirectorioTemporal temporal;
    const fs::path proyecto = crearProyectoSimple(temporal.ruta, "release_build", false);

    DirectorioActual cwd(proyecto);
    CompilacionFalsa falsa;
    falsa.escribirArtefacto = true;

    OpcionesConstruir opciones;
    opciones.perfil = Perfil::Produccion;

    const int rc = construirPaquete(opciones, falsa.dependencias());

    CHECK(rc == 0, "construir --release deberia tener exito (rc=" << rc << ")");
    CHECK(falsa.llamadas.size() == 1, "construir deberia compilar una vez");
    if (falsa.llamadas.size() == 1) {
        const OpcionesCompilacion& compilacion = falsa.llamadas.front();
        CHECK(terminaCon(fs::path(compilacion.salida).generic_string(),
                         "destino/produccion/release_build" + sufijoEjecutable()),
              "el artefacto deberia ir a destino/produccion: "
                  << compilacion.salida);
        CHECK(compilacion.perfil.optimizacion == 2,
              "produccion deberia usar optimizacion 2");
        CHECK(!compilacion.perfil.simbolos,
              "produccion no deberia conservar simbolos");
        CHECK(compilacion.perfil.pasesIR,
              "produccion con optimizacion > 0 deberia aplicar pases de IR");
    }
    CHECK(!fs::exists(proyecto / "destino" / "depuracion"),
          "no deberia crearse destino/depuracion en un build de produccion");
}

static void prueba_construir_perfiles_del_manifiesto() {
    DirectorioTemporal temporal;
    const std::string manifiesto =
        "paquete:\n"
        "  nombre: ajustado\n"
        "  version: 1.2.3\n"
        "objetivo:\n"
        "  tipo: binario\n"
        "  entrada: fuente/principal.lat\n"
        "  salida: mi_app\n"
        "perfiles:\n"
        "  depuracion:\n"
        "    optimizacion: 1\n"
        "    simbolos: falso\n"
        "  produccion:\n"
        "    optimizacion: 3\n"
        "    simbolos: cierto\n";
    const fs::path proyecto =
        crearProyectoSimple(temporal.ruta, "ajustado", false, manifiesto);

    DirectorioActual cwd(proyecto);
    CompilacionFalsa falsa;

    CHECK(construirPaquete(OpcionesConstruir{}, falsa.dependencias()) == 0,
          "construir con perfiles personalizados deberia tener exito");
    if (falsa.llamadas.size() == 1) {
        const OpcionesCompilacion& compilacion = falsa.llamadas.front();
        CHECK(terminaCon(fs::path(compilacion.salida).generic_string(),
                         "destino/depuracion/mi_app" + sufijoEjecutable()),
              "objetivo.salida deberia nombrar el artefacto: "
                  << compilacion.salida);
        CHECK(compilacion.perfil.optimizacion == 1,
              "el manifiesto deberia sobrescribir optimizacion de depuracion");
        CHECK(!compilacion.perfil.simbolos,
              "el manifiesto deberia sobrescribir simbolos de depuracion");
        CHECK(!compilacion.perfil.pasesIR,
              "depuracion nunca aplica pases de IR");
    }

    CompilacionFalsa falsaProduccion;
    OpcionesConstruir opciones;
    opciones.perfil = Perfil::Produccion;
    CHECK(construirPaquete(opciones, falsaProduccion.dependencias()) == 0,
          "construir --release con perfiles personalizados deberia tener exito");
    if (falsaProduccion.llamadas.size() == 1) {
        const OpcionesCompilacion& compilacion = falsaProduccion.llamadas.front();
        CHECK(compilacion.perfil.optimizacion == 3,
              "el manifiesto deberia sobrescribir optimizacion de produccion");
        CHECK(compilacion.perfil.simbolos,
              "el manifiesto deberia sobrescribir simbolos de produccion");
        CHECK(compilacion.perfil.pasesIR,
              "produccion con optimizacion 3 deberia aplicar pases de IR");
    }
}

static void prueba_construir_biblioteca() {
    DirectorioTemporal temporal;
    const fs::path proyecto = crearProyectoSimple(temporal.ruta, "utilidades", true);

    DirectorioActual cwd(proyecto);

    CompilacionFalsa falsaC;
    OpcionesConstruir opcionesC;
    opcionesC.backend = "c";
    CHECK(construirPaquete(opcionesC, falsaC.dependencias()) == 0,
          "construir una biblioteca en C deberia tener exito");
    if (falsaC.llamadas.size() == 1) {
        const OpcionesCompilacion& opciones = falsaC.llamadas.front();
        CHECK(terminaCon(fs::path(opciones.rutaFuente).generic_string(),
                         "fuente/biblioteca.lat"),
              "la entrada de la biblioteca deberia ser fuente/biblioteca.lat");
        CHECK(terminaCon(fs::path(opciones.salida).generic_string(),
                         "destino/depuracion/utilidades.c"),
              "el artefacto C deberia llamarse utilidades.c: "
                  << opciones.salida);
        CHECK(opciones.soloC, "una biblioteca C usa --solo-c");
        CHECK(!opciones.soloIr, "una biblioteca C no usa --solo-ir");
    }

    CompilacionFalsa falsaLlvm;
    OpcionesConstruir opcionesLlvm;
    opcionesLlvm.backend = "llvm";
    CHECK(construirPaquete(opcionesLlvm, falsaLlvm.dependencias()) == 0,
          "construir una biblioteca en LLVM deberia tener exito");
    if (falsaLlvm.llamadas.size() == 1) {
        const OpcionesCompilacion& opciones = falsaLlvm.llamadas.front();
        CHECK(terminaCon(fs::path(opciones.salida).generic_string(),
                         "destino/depuracion/utilidades.ll"),
              "el artefacto LLVM deberia llamarse utilidades.ll: "
                  << opciones.salida);
        CHECK(opciones.soloIr, "una biblioteca LLVM usa --solo-ir");
        CHECK(!opciones.soloC, "una biblioteca LLVM no usa --solo-c");
    }
}

static void prueba_construir_limpia_artefacto_parcial() {
    DirectorioTemporal temporal;
    const fs::path proyecto = crearProyectoSimple(temporal.ruta, "falla_build", false);

    DirectorioActual cwd(proyecto);
    CompilacionFalsa falsa;
    falsa.escribirArtefacto = true;
    falsa.resultado = 1;

    const int rc = construirPaquete(OpcionesConstruir{}, falsa.dependencias());

    CHECK(rc == 1, "un fallo de compilacion deberia devolver rc=1, fue " << rc);
    CHECK(falsa.llamadas.size() == 1, "el compilador deberia haberse invocado");
    if (falsa.llamadas.size() == 1) {
        const std::string artefacto = falsa.llamadas.front().salida;
        CHECK(!fs::exists(artefacto),
              "un fallo no deberia dejar el artefacto parcial: " << artefacto);
        fs::path pdb = artefacto;
        pdb.replace_extension(".pdb");
        CHECK(!fs::exists(pdb),
              "un fallo no deberia dejar el .pdb parcial: " << pdb.string());
    }
}

static void prueba_construir_subdirectorio() {
    DirectorioTemporal temporal;
    const fs::path proyecto = crearProyectoSimple(temporal.ruta, "subdir_build", false);

    DirectorioActual cwd(proyecto / "fuente");
    CompilacionFalsa falsa;

    CHECK(construirPaquete(OpcionesConstruir{}, falsa.dependencias()) == 0,
          "construir deberia encontrar el manifiesto en un directorio padre");
    CHECK(falsa.llamadas.size() == 1,
          "construir desde un subdirectorio deberia compilar una vez");
    if (falsa.llamadas.size() == 1) {
        CHECK(terminaCon(fs::path(falsa.llamadas.front().salida).generic_string(),
                         "destino/depuracion/subdir_build" + sufijoEjecutable()),
              "el artefacto deberia resolverse contra el directorio del "
              "manifiesto, no contra el cwd");
    }
}

static void prueba_construir_manifiesto_explicito() {
    DirectorioTemporal temporal;
    const fs::path proyecto = crearProyectoSimple(temporal.ruta, "explicito", false);

    // El cwd no contiene ningún manifiesto: --manifiesto (archivo o
    // directorio) debe omitir la búsqueda hacia arriba.
    DirectorioActual cwd(temporal.ruta);

    CompilacionFalsa porArchivo;
    OpcionesConstruir opcionesArchivo;
    opcionesArchivo.manifiesto = (proyecto / "latino.yaml").string();
    CHECK(construirPaquete(opcionesArchivo, porArchivo.dependencias()) == 0,
          "--manifiesto con un archivo deberia tener exito");
    CHECK(porArchivo.llamadas.size() == 1,
          "--manifiesto con un archivo deberia compilar");

    CompilacionFalsa porDirectorio;
    OpcionesConstruir opcionesDirectorio;
    opcionesDirectorio.manifiesto = proyecto.string();
    CHECK(construirPaquete(opcionesDirectorio, porDirectorio.dependencias()) == 0,
          "--manifiesto con un directorio deberia tener exito");
    CHECK(porDirectorio.llamadas.size() == 1,
          "--manifiesto con un directorio deberia compilar");

    CompilacionFalsa inexistente;
    OpcionesConstruir opcionesInexistente;
    opcionesInexistente.manifiesto =
        (temporal.ruta / "no_existe" / "latino.yaml").string();
    CHECK(construirPaquete(opcionesInexistente, inexistente.dependencias()) == 2,
          "un --manifiesto inexistente deberia dar rc=2");
    CHECK(inexistente.llamadas.empty(),
          "no deberia compilarse nada con un --manifiesto inexistente");
}

static void prueba_construir_errores() {
    DirectorioTemporal temporal;

    // Sin manifiesto en el cwd ni en sus padres.
    {
        DirectorioActual cwd(temporal.ruta);
        CompilacionFalsa falsa;
        CHECK(construirPaquete(OpcionesConstruir{}, falsa.dependencias()) == 2,
              "sin manifiesto deberia dar rc=2");
        CHECK(falsa.llamadas.empty(), "sin manifiesto no se compila");
    }

    // Manifiesto invalido: nombre con mayusculas.
    {
        const fs::path proyecto =
            crearProyectoSimple(temporal.ruta, "invalido", false,
                                "paquete:\n"
                                "  nombre: Invalido\n"
                                "  version: 0.1.0\n");
        DirectorioActual cwd(proyecto);
        CompilacionFalsa falsa;
        CHECK(construirPaquete(OpcionesConstruir{}, falsa.dependencias()) == 2,
              "un manifiesto invalido deberia dar rc=2");
        CHECK(falsa.llamadas.empty(), "un manifiesto invalido no compila");
    }

    // Entrada declarada que no existe en disco.
    {
        const fs::path proyecto =
            crearProyectoSimple(temporal.ruta, "sin_entrada", false);
        std::error_code error;
        fs::remove(proyecto / "fuente" / "principal.lat", error);
        DirectorioActual cwd(proyecto);
        CompilacionFalsa falsa;
        CHECK(construirPaquete(OpcionesConstruir{}, falsa.dependencias()) == 2,
              "una entrada inexistente deberia dar rc=2");
        CHECK(falsa.llamadas.empty(), "una entrada inexistente no compila");
    }

    // Backend desconocido.
    {
        const fs::path proyecto =
            crearProyectoSimple(temporal.ruta, "backend_malo", false);
        DirectorioActual cwd(proyecto);
        CompilacionFalsa falsa;
        OpcionesConstruir opciones;
        opciones.backend = "java";
        CHECK(construirPaquete(opciones, falsa.dependencias()) == 2,
              "un backend desconocido deberia dar rc=2");
        CHECK(falsa.llamadas.empty(), "un backend desconocido no compila");
    }
}

// ---------------------------------------------------------------------------
// Fase P7: `latino ejecutar` con dependencias inyectadas
// ---------------------------------------------------------------------------

static void prueba_ejecutar_binario() {
    DirectorioTemporal temporal;
    const fs::path proyecto = crearProyectoSimple(temporal.ruta, "hola_run", false);

    DirectorioActual cwd(proyecto);
    CompilacionFalsa falsa;
    falsa.escribirArtefacto = true;

    const std::vector<std::string> argumentos = {"uno", "dos"};
    const int rc = ejecutarPaquete(OpcionesConstruir{}, argumentos,
                                   falsa.dependencias());

    CHECK(rc == 0, "ejecutar de un binario deberia tener exito (rc=" << rc << ")");
    CHECK(falsa.llamadas.size() == 1, "ejecutar deberia compilar una vez");
    CHECK(falsa.ejecutables.size() == 1, "ejecutar deberia lanzar el artefacto");
    if (falsa.llamadas.size() == 1 && falsa.ejecutables.size() == 1) {
        const OpcionesCompilacion& compilacion = falsa.llamadas.front();
        CHECK(terminaCon(fs::path(compilacion.salida).generic_string(),
                         "destino/depuracion/hola_run" + sufijoEjecutable()),
              "ejecutar deberia compilar a destino/depuracion: "
                  << compilacion.salida);
        CHECK(compilacion.perfil.aplicarPerfil &&
                  compilacion.perfil.optimizacion == 0 &&
                  compilacion.perfil.simbolos && !compilacion.perfil.pasesIR,
              "ejecutar sin --release deberia usar el perfil depuracion");
        CHECK(falsa.ejecutables.front() == compilacion.salida,
              "deberia ejecutarse el artefacto recien compilado");
        CHECK(falsa.argumentos.front() == argumentos,
              "los argumentos del programa deberian llegar intactos");
    }
}

static void prueba_ejecutar_produccion() {
    DirectorioTemporal temporal;
    const fs::path proyecto =
        crearProyectoSimple(temporal.ruta, "run_release", false);

    DirectorioActual cwd(proyecto);
    CompilacionFalsa falsa;
    falsa.escribirArtefacto = true;

    OpcionesConstruir opciones;
    opciones.perfil = Perfil::Produccion;

    const int rc = ejecutarPaquete(opciones, {}, falsa.dependencias());

    CHECK(rc == 0, "ejecutar --release deberia tener exito (rc=" << rc << ")");
    CHECK(falsa.ejecutables.size() == 1,
          "ejecutar --release deberia lanzar el artefacto");
    if (falsa.llamadas.size() == 1 && falsa.ejecutables.size() == 1) {
        const OpcionesCompilacion& compilacion = falsa.llamadas.front();
        CHECK(terminaCon(fs::path(compilacion.salida).generic_string(),
                         "destino/produccion/run_release" + sufijoEjecutable()),
              "ejecutar --release deberia compilar a destino/produccion: "
                  << compilacion.salida);
        CHECK(compilacion.perfil.optimizacion == 2 &&
                  !compilacion.perfil.simbolos && compilacion.perfil.pasesIR,
              "ejecutar --release deberia usar el perfil produccion");
        CHECK(falsa.argumentos.front().empty(),
              "sin argumentos tras --, la lista deberia llegar vacia");
    }
    CHECK(!fs::exists(proyecto / "destino" / "depuracion"),
          "ejecutar --release no deberia crear destino/depuracion/");
}

static void prueba_ejecutar_propaga_codigo() {
    DirectorioTemporal temporal;
    const fs::path proyecto = crearProyectoSimple(temporal.ruta, "run_codigo", false);

    DirectorioActual cwd(proyecto);
    CompilacionFalsa falsa;
    falsa.escribirArtefacto = true;
    falsa.resultadoEjecucion = 7;

    const int rc = ejecutarPaquete(OpcionesConstruir{}, {}, falsa.dependencias());

    CHECK(rc == 7, "ejecutar deberia propagar el codigo de salida (rc=" << rc
                                                                      << ")");
    CHECK(falsa.ejecutables.size() == 1,
          "ejecutar deberia lanzar el programa aunque devuelva 7");
}

static void prueba_ejecutar_biblioteca() {
    DirectorioTemporal temporal;
    const fs::path proyecto = crearProyectoSimple(temporal.ruta, "utilidades", true);

    DirectorioActual cwd(proyecto);
    CompilacionFalsa falsa;

    const int rc = ejecutarPaquete(OpcionesConstruir{}, {}, falsa.dependencias());

    CHECK(rc == 2, "ejecutar una biblioteca deberia dar rc=2, fue " << rc);
    CHECK(falsa.llamadas.empty(),
          "una biblioteca no deberia compilarse al ejecutar");
    CHECK(falsa.ejecutables.empty(),
          "una biblioteca nunca deberia lanzarse como programa");
    CHECK(!fs::exists(proyecto / "destino"),
          "rechazar una biblioteca no deberia crear destino/");
}

static void prueba_ejecutar_falla_construccion() {
    DirectorioTemporal temporal;
    const fs::path proyecto = crearProyectoSimple(temporal.ruta, "run_falla", false);

    DirectorioActual cwd(proyecto);
    CompilacionFalsa falsa;
    falsa.escribirArtefacto = true;
    falsa.resultado = 1;

    const int rc = ejecutarPaquete(OpcionesConstruir{}, {}, falsa.dependencias());

    CHECK(rc == 1, "un fallo de compilacion deberia dar rc=1, fue " << rc);
    CHECK(falsa.llamadas.size() == 1, "el compilador deberia haberse invocado");
    CHECK(falsa.ejecutables.empty(),
          "si la compilacion falla no deberia ejecutarse nada");
    if (falsa.llamadas.size() == 1) {
        CHECK(!fs::exists(falsa.llamadas.front().salida),
              "el artefacto parcial no deberia quedar tras el fallo");
    }
}

int main() {
    prueba_nuevo_binario();
    prueba_nuevo_biblioteca();
    prueba_conflicto_bin_lib();
    prueba_directorio_existente();
    prueba_nombres_invalidos();
    prueba_nombres_validos();
    prueba_bin_explicito();
    prueba_ayuda();

    // Fase P6: `latino construir`
    prueba_construir_binario_depuracion();
    prueba_construir_produccion();
    prueba_construir_perfiles_del_manifiesto();
    prueba_construir_biblioteca();
    prueba_construir_limpia_artefacto_parcial();
    prueba_construir_subdirectorio();
    prueba_construir_manifiesto_explicito();
    prueba_construir_errores();

    // Fase P7: `latino ejecutar`
    prueba_ejecutar_binario();
    prueba_ejecutar_produccion();
    prueba_ejecutar_propaga_codigo();
    prueba_ejecutar_biblioteca();
    prueba_ejecutar_falla_construccion();

    std::cout << "\nComprobaciones: " << g_checks << "   Fallos: " << g_fallos
              << std::endl;
    if (g_fallos == 0) {
        std::cout << "TODAS LAS PRUEBAS DEL MANEJADOR DE PAQUETES PASARON."
                  << std::endl;
    }
    return g_fallos == 0 ? 0 : 1;
}
