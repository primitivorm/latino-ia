// test_repl.cpp — pruebas unitarias del orquestador R4 (PLAN_REPL.md).

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "sesion_repl.h"

extern "C" {
#include "latino.h"
}

namespace fs = std::filesystem;

static int g_fallos = 0;
static int g_checks = 0;

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            ++g_fallos;                                                        \
            std::cerr << "  FALLO [linea " << __LINE__ << "]: " << msg << "\n"; \
        }                                                                      \
    } while (0)

static ResultadoCelda evaluar(SesionRepl& sesion, std::ostringstream& salida,
                              std::ostringstream& errores,
                              const std::string& fuente,
                              EstadoCelda estadoEsperado,
                              const std::string& salidaEsperada) {
    const std::string antes = salida.str();
    const std::string erroresAntes = errores.str();
    ResultadoCelda resultado = sesion.evaluar(fuente);
    CHECK(resultado.estado == estadoEsperado,
          "estado inesperado para '" << fuente << "': "
          << static_cast<int>(resultado.estado) << " vs "
          << static_cast<int>(estadoEsperado) << "\n"
          << errores.str().substr(erroresAntes.size()));
    const std::string nuevaSalida = salida.str().substr(antes.size());
    CHECK(nuevaSalida == salidaEsperada,
          "salida inesperada para '" << fuente << "': '" << nuevaSalida
          << "' vs '" << salidaEsperada << "'");
    return resultado;
}

static void prueba_persistencia_y_ans() {
    std::ostringstream salida;
    std::ostringstream errores;
    SesionRepl sesion(salida, errores);
    CHECK(sesion.errorInicial().empty(),
          "SesionRepl debe iniciar: " << sesion.errorInicial());
    if (!sesion.errorInicial().empty()) return;

    evaluar(sesion, salida, errores, "x = 1\n", EstadoCelda::Ok, "");
    evaluar(sesion, salida, errores, "x + 1\n", EstadoCelda::Ok, "2\n");
    evaluar(sesion, salida, errores, "x = 4\n", EstadoCelda::Ok, "");
    evaluar(sesion, salida, errores, "ans\n", EstadoCelda::Ok, "2\n");

    evaluar(sesion, salida, errores,
            "funcion doble(n)\n"
            "    retornar n * 2\n"
            "fin\n",
            EstadoCelda::Ok, "");
    evaluar(sesion, salida, errores, "doble(21)\n", EstadoCelda::Ok, "42\n");

    evaluar(sesion, salida, errores,
            "clase Punto\n"
            "    publico x: numero\n"
            "    funcion Punto(x: numero)\n"
            "        este.x = x\n"
            "    fin\n"
            "fin\n",
            EstadoCelda::Ok, "");
    evaluar(sesion, salida, errores, "nuevo Punto(2).x\n",
            EstadoCelda::Ok, "2\n");

    evaluar(sesion, salida, errores,
            "enum Color:\n"
            "    Rojo,\n"
            "    Verde\n"
            "fin\n",
            EstadoCelda::Ok, "");
    evaluar(sesion, salida, errores, "Color.Verde\n", EstadoCelda::Ok, "Verde\n");

    evaluar(sesion, salida, errores,
            "macro doble_macro(x)\n"
            "    retornar quote $x * 2 fin\n"
            "fin\n",
            EstadoCelda::Ok, "");
    evaluar(sesion, salida, errores, "@doble_macro 21\n",
            EstadoCelda::Ok, "42\n");
}

static void prueba_error_runtime_y_rollback() {
    std::ostringstream salida;
    std::ostringstream errores;
    SesionRepl sesion(salida, errores);
    CHECK(sesion.errorInicial().empty(),
          "SesionRepl debe iniciar: " << sesion.errorInicial());
    if (!sesion.errorInicial().empty()) return;

    evaluar(sesion, salida, errores, "x = 7\n", EstadoCelda::Ok, "");
    evaluar(sesion, salida, errores, "1 / 0\n",
            EstadoCelda::ErrorRuntime, "");
    evaluar(sesion, salida, errores, "x + 1\n", EstadoCelda::Ok, "8\n");

    const size_t antes = sesion.celdas().size();
    evaluar(sesion, salida, errores,
            "funcion mala()\n"
            "    retornar inexistente\n"
            "fin\n",
            EstadoCelda::ErrorSemantico, "");
    CHECK(sesion.celdas().size() == antes,
          "una celda semantica invalida no debe agregarse");
    evaluar(sesion, salida, errores,
            "funcion mala()\n"
            "    retornar 5\n"
            "fin\n",
            EstadoCelda::Ok, "");
    evaluar(sesion, salida, errores, "mala()\n", EstadoCelda::Ok, "5\n");

    evaluar(sesion, salida, errores,
            "macro temporal(x)\n"
            "    retornar quote $x fin\n"
            "fin\n"
            "z = inexistente\n",
            EstadoCelda::ErrorSemantico, "");
    evaluar(sesion, salida, errores, "@temporal 1\n",
            EstadoCelda::ErrorSintaxis, "");

}

static void prueba_raices_gc() {
    std::ostringstream salida;
    std::ostringstream errores;
    SesionRepl sesion(salida, errores);
    CHECK(sesion.errorInicial().empty(),
          "SesionRepl debe iniciar: " << sesion.errorInicial());
    if (!sesion.errorInicial().empty()) return;

    evaluar(sesion, salida, errores, "texto = \"persistente\"\n",
            EstadoCelda::Ok, "");
    lat_recoger(lat_nulo());
    evaluar(sesion, salida, errores, "texto\n", EstadoCelda::Ok,
            "persistente\n");
}

static void prueba_reiniciar() {
    std::ostringstream salida;
    std::ostringstream errores;
    SesionRepl sesion(salida, errores);
    CHECK(sesion.errorInicial().empty(),
          "SesionRepl debe iniciar: " << sesion.errorInicial());
    if (!sesion.errorInicial().empty()) return;

    evaluar(sesion, salida, errores, "v = 9\n", EstadoCelda::Ok, "");
    evaluar(sesion, salida, errores,
            "funcion reiniciada()\n"
            "    retornar 5\n"
            "fin\n",
            EstadoCelda::Ok, "");
    evaluar(sesion, salida, errores,
            "clase Reiniciada\n"
            "    publico x: numero\n"
            "    funcion Reiniciada(x: numero)\n"
            "        este.x = x\n"
            "    fin\n"
            "fin\n",
            EstadoCelda::Ok, "");
    evaluar(sesion, salida, errores,
            "macro reiniciada_macro(x)\n"
            "    retornar quote $x fin\n"
            "fin\n",
            EstadoCelda::Ok, "");

    sesion.reiniciar();
    CHECK(sesion.errorInicial().empty(),
          "reiniciar debe crear otro JIT: " << sesion.errorInicial());
    CHECK(sesion.celdas().empty(), "reiniciar debe limpiar las fuentes");
    evaluar(sesion, salida, errores, "v\n", EstadoCelda::ErrorSemantico, "");
    evaluar(sesion, salida, errores, "reiniciada()\n",
            EstadoCelda::ErrorSemantico, "");
    evaluar(sesion, salida, errores, "nuevo Reiniciada(1)\n",
            EstadoCelda::ErrorSemantico, "");
    evaluar(sesion, salida, errores, "@reiniciada_macro 1\n",
            EstadoCelda::ErrorSintaxis, "");

    // `ans` del preludio queda como nulo: no imprime eco tras el reinicio
    // (las celdas con error tampoco lo actualizan).
    evaluar(sesion, salida, errores, "ans\n", EstadoCelda::Ok, "");

    evaluar(sesion, salida, errores, "v = 3\n", EstadoCelda::Ok, "");
    evaluar(sesion, salida, errores, "v\n", EstadoCelda::Ok, "3\n");
}

static void prueba_guardar_cargar() {
    std::ostringstream salida;
    std::ostringstream errores;
    SesionRepl sesion(salida, errores);
    CHECK(sesion.errorInicial().empty(),
          "SesionRepl debe iniciar: " << sesion.errorInicial());
    if (!sesion.errorInicial().empty()) return;

    evaluar(sesion, salida, errores, "archivo = 41\n", EstadoCelda::Ok, "");
    evaluar(sesion, salida, errores,
            "funcion cuarenta_y_dos()\n"
            "    retornar 42\n"
            "fin\n",
            EstadoCelda::Ok, "");
    evaluar(sesion, salida, errores, "cuarenta_y_dos()\n", EstadoCelda::Ok,
            "42\n");

    fs::path ruta = fs::temp_directory_path() / "latino_repl_test.lat";
    CHECK(sesion.guardar(ruta.string()), "guardar debe escribir el archivo");

    // R7: el fallo de escritura deja un motivo claro para el front-end.
    std::string motivo;
    CHECK(!sesion.guardar((ruta.string() + ".sub/x.lat"), &motivo),
          "guardar debe fallar si el directorio no existe");
    CHECK(!motivo.empty(), "guardar debe explicar el fallo de escritura");
    std::ifstream archivo(ruta, std::ios::binary);
    std::ostringstream contenido;
    contenido << archivo.rdbuf();
    archivo.close();
    CHECK(contenido.str().find("archivo = 41") != std::string::npos,
          "guardar debe conservar la fuente");

    SesionRepl otraSesion(salida, errores);
    CHECK(otraSesion.errorInicial().empty(),
          "la sesion de carga debe iniciar: " << otraSesion.errorInicial());
    if (otraSesion.errorInicial().empty()) {
        evaluar(otraSesion, salida, errores,
                "carga = 5\n"
                "carga + 1\n",
                EstadoCelda::Ok, "6\n");
        CHECK(otraSesion.cargar(ruta.string()).esOk(),
              "cargar debe evaluar el archivo");
        evaluar(otraSesion, salida, errores, "archivo\n",
                EstadoCelda::Ok, "41\n");
        evaluar(otraSesion, salida, errores, "cuarenta_y_dos()\n",
                EstadoCelda::Ok, "42\n");
    }

    std::error_code ec;
    fs::remove(ruta, ec);
    CHECK(!ec, "debe poder limpiar el archivo temporal");
    CHECK(!otraSesion.cargar((ruta.string() + ".ausente")).esOk(),
          "cargar debe informar un archivo inexistente");
}

int main() {
    prueba_persistencia_y_ans();
    prueba_error_runtime_y_rollback();
    prueba_raices_gc();
    prueba_reiniciar();
    prueba_guardar_cargar();
    lat_liberar_todo();

    std::cout << "test_repl: " << g_checks << " comprobaciones, "
              << g_fallos << " fallos\n";
    return g_fallos == 0 ? 0 : 1;
}
