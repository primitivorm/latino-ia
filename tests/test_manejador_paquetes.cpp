// test_manejador_paquetes.cpp
//
// Pruebas unitarias del manejador de paquetes (input/PLAN_MANEJADOR_PAQUETES.md,
// fase P4): `latino nuevo` en sus dos plantillas, nombres invalidos y
// reservados, conflicto --bin/--lib, directorio existente y compatibilidad del
// manifiesto generado con el esquema de P3. Las fases P6/P7 amplian esta suite
// con `construir`/`ejecutar` mediante dependencias inyectadas.

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "manejador_paquetes.h"
#include "manifiesto.h"

namespace fs = std::filesystem;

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

int main() {
    prueba_nuevo_binario();
    prueba_nuevo_biblioteca();
    prueba_conflicto_bin_lib();
    prueba_directorio_existente();
    prueba_nombres_invalidos();
    prueba_nombres_validos();
    prueba_bin_explicito();
    prueba_ayuda();

    std::cout << "\nComprobaciones: " << g_checks << "   Fallos: " << g_fallos
              << std::endl;
    if (g_fallos == 0) {
        std::cout << "TODAS LAS PRUEBAS DEL MANEJADOR DE PAQUETES PASARON."
                  << std::endl;
    }
    return g_fallos == 0 ? 0 : 1;
}
