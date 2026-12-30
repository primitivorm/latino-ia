// test_librerias_nativas.cpp — PLAN_IA.md (IA4):
//
// 1. Registro centralizado de librerías nativas (include/librerias_nativas.h):
//    nombres canónicos, alias (`diccionario` -> `dic`), prefijos C `lat_<lib>_`
//    y librerías futuras registradas (serializacion/tokenizador/http).
// 2. Carga selectiva de runtime/libs/*.c: `seleccionarFuentesRuntime()` con
//    lista vacía (un programa como hola.lat) compila latino.c + su cierre base
//    (dic/lista/paquete) y NO compila tensor.c ni el resto de librerías; usar
//    una librería incluye su .c y sus dependencias transitivas.

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <set>
#include <string>
#include <vector>

#include "invocador_c.h"
#include "librerias_nativas.h"

namespace fs = std::filesystem;

static int g_checks = 0;
static int g_fallos = 0;

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            ++g_fallos;                                                        \
            std::cerr << "  FALLO [linea " << __LINE__ << "]: " << msg << "\n"; \
        }                                                                      \
    } while (0)

static bool fuente(const std::vector<std::string>& fuentes, const std::string& nombre) {
    for (const std::string& ruta : fuentes) {
        if (fs::path(ruta).filename() == nombre) return true;
    }
    return false;
}

int main(int argc, char* argv[]) {
    const fs::path runtimeDir = (argc > 1) ? fs::path(argv[1])
                                           : (fs::path("runtime"));
    const fs::path libsDir = runtimeDir / "libs";

    // --- Registro central ---------------------------------------------------
    CHECK(nombreCanonicoLibreria("cadena") == "cadena", "cadena canónica");
    CHECK(nombreCanonicoLibreria("diccionario") == "dic",
          "diccionario es alias de dic");
    CHECK(nombreCanonicoLibreria("dic") == "dic", "dic canónica");
    CHECK(nombreCanonicoLibreria("tensor") == "tensor", "tensor canónica");
    CHECK(nombreCanonicoLibreria("no_existe").empty(),
          "nombre desconocido no es librería");
    CHECK(esLibreriaNativa("ia") && esLibreriaNativa("binario") &&
              esLibreriaNativa("hilos") && esLibreriaNativa("sis") &&
              esLibreriaNativa("archivo") && esLibreriaNativa("mate") &&
              esLibreriaNativa("lista") && esLibreriaNativa("paquete"),
          "librerías actuales registradas");
    CHECK(esLibreriaNativa("serializacion") &&
              esLibreriaNativa("tokenizador") && esLibreriaNativa("http"),
          "librerías futuras registradas sin editar listas a mano");
    CHECK(prefijoLibreriaNativa("tensor") == "lat_tensor_" &&
              prefijoLibreriaNativa("diccionario") == "lat_dic_" &&
              prefijoLibreriaNativa("ia") == "lat_ia_" &&
              prefijoLibreriaNativa("no_existe").empty(),
          "prefijos C lat_<lib>_");

    // --- Carga selectiva ----------------------------------------------------
    const std::vector<std::string> hola =
        seleccionarFuentesRuntime(runtimeDir.string(), {}, true);
    CHECK(fuente(hola, "latino.c") && fuente(hola, "dic.c") &&
              fuente(hola, "lista.c") && fuente(hola, "paquete.c"),
          "lista vacía: latino.c + cierre base dic/lista/paquete");
    CHECK(!fuente(hola, "tensor.c"),
          "un programa como hola.lat NO compila tensor.c");
    CHECK(!fuente(hola, "ia.c") && !fuente(hola, "binario.c") &&
              !fuente(hola, "cadena.c") && !fuente(hola, "mate.c") &&
              !fuente(hola, "sis.c") && !fuente(hola, "archivo.c") &&
              !fuente(hola, "hilos.c"),
          "lista vacía no compila ninguna librería opcional");
    CHECK(hola.size() == 4, "cierre base tiene exactamente 4 fuentes");

    const std::vector<std::string> tensor =
        seleccionarFuentesRuntime(runtimeDir.string(), {"tensor"}, true);
    CHECK(fuente(tensor, "tensor.c") && fuente(tensor, "ia.c") &&
              fuente(tensor, "latino.c"),
          "usar tensor compila tensor.c y su dependencia ia.c");
    CHECK(!fuente(tensor, "binario.c") && !fuente(tensor, "cadena.c"),
          "usar tensor no compila librerías ajenas");

    const std::vector<std::string> alias =
        seleccionarFuentesRuntime(runtimeDir.string(), {"diccionario"}, true);
    CHECK(fuente(alias, "dic.c") && !fuente(alias, "tensor.c"),
          "alias diccionario resuelve a dic.c");

    const std::vector<std::string> cadena =
        seleccionarFuentesRuntime(runtimeDir.string(), {"cadena"}, true);
    CHECK(fuente(cadena, "cadena.c") && fuente(cadena, "dic.c") &&
              !fuente(cadena, "tensor.c"),
          "cadena arrastra dic.c sin compilar tensor.c");

    const std::vector<std::string> binario =
        seleccionarFuentesRuntime(runtimeDir.string(), {"binario"}, true);
    CHECK(fuente(binario, "binario.c") && fuente(binario, "latino.c") &&
              !fuente(binario, "tensor.c"),
          "binario compila binario.c + latino.c");

    const std::vector<std::string> repetida =
        seleccionarFuentesRuntime(runtimeDir.string(), {"tensor", "ia", "tensor"}, true);
    CHECK(repetida == tensor, "cierre idempotente y en orden determinista");

    const std::vector<std::string> todas =
        seleccionarFuentesRuntime(runtimeDir.string(), {}, false);
    CHECK(fuente(todas, "tensor.c") && fuente(todas, "binario.c") &&
              fuente(todas, "ia.c") && fuente(todas, "hilos.c"),
          "modo no selectivo incluye todas las librerías (legado)");
    CHECK(std::is_sorted(todas.begin(), todas.end()),
          "modo no selectivo en orden determinista");

    // Cada librería registrada que ya tenga .c se incluye al pedirla; y el
    // cierre de dependencias siempre contiene los .c declarados.
    for (const LibreriaNativa& lib : libreriasNativas()) {
        if (!fs::exists(libsDir / (std::string(lib.nombre) + ".c"))) continue;
        const std::vector<std::string> sel =
            seleccionarFuentesRuntime(runtimeDir.string(), {lib.nombre}, true);
        CHECK(fuente(sel, std::string(lib.nombre) + ".c"),
              "seleccionar " << lib.nombre << " incluye su .c");
        for (const std::string& dep : dependenciasLibreriaNativa(lib.nombre)) {
            CHECK(fuente(sel, dep + ".c"),
                  "seleccionar " << lib.nombre << " incluye dependencia " << dep);
        }
    }

    std::cout << "\nResultado: " << g_checks << " comprobaciones, "
              << g_fallos << " fallos.\n";
    return g_fallos == 0 ? 0 : 1;
}
