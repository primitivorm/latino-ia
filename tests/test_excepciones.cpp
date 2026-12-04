// test_excepciones.cpp — Excepciones estilo TypeScript (input/PLAN_EXCEPCIONES.md).
// Pruebas unitarias del parser y codegen C para lanzar / intentar / atrapar / finalmente.

#include <iostream>
#include <memory>
#include <string>

#include "ast.h"
#include "compiler.h"
#include "lexer.h"
#include "parser.h"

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

static std::string generar(const std::string& src) {
    Lexer lexer(src);
    Parser parser(lexer);
    auto prog = parser.parse();
    if (!prog) return "<nullptr>";
    GeneradorC gen;
    return gen.generar(*prog);
}

static bool contiene(const std::string& t, const std::string& sub) {
    return t.find(sub) != std::string::npos;
}

static void esperar(const std::string& nombre, const std::string& src,
                    const std::string& fragmento) {
    std::string c = generar(src);
    CHECK(contiene(c, fragmento),
          nombre << ": deberia contener '" << fragmento << "'\n--- generado ---\n" << c);
}

static void prueba_lanzar_parser() {
    // lanzar expresion
    std::string src =
        "clase Error\n"
        "    fun Error(mensaje: cadena)\n"
        "        este.mensaje = mensaje\n"
        "    fin\n"
        "fin\n"
        "lanzar nuevo Error(\"fallo\")\n";
    std::string c = generar(src);
    CHECK(contiene(c, "lat_lanzar("), "lanzar debe generar lat_lanzar(...)");
    CHECK(contiene(c, "lat_obj_nuevo("), "lanzar con nuevo debe generar lat_obj_nuevo");
    CHECK(contiene(c, "lat_cadena("), "lanzar con cadena debe generar lat_cadena");
}

static void prueba_intentar_atrapar_parser() {
    // intentar / atrapar sin tipo (atrapar todo)
    std::string c = generar(
        "intentar\n"
        "    lanzar nuevo Error(\"x\")\n"
        "atrapar (e)\n"
        "    escribir(e)\n"
        "fin\n");
    CHECK(contiene(c, "lat_intentar_push()"),
          "intentar debe generar lat_intentar_push()");
    CHECK(contiene(c, "lat_intentar_pop()"),
          "intentar/atrapar debe generar lat_intentar_pop()");
    CHECK(contiene(c, "lat_obtener_excepcion()"),
          "atrapar debe generar lat_obtener_excepcion()");
    CHECK(contiene(c, "if ("), "atrapar sin tipo debe generar if (1)");
    CHECK(contiene(c, "setjmp("),
          "intentar debe generar setjmp()");
}

static void prueba_intentar_atrapar_con_tipo() {
    // intentar / atrapar (e: Error)
    std::string c = generar(
        "intentar\n"
        "    lanzar nuevo Error(\"x\")\n"
        "atrapar (e: Error)\n"
        "    escribir(e.mensaje)\n"
        "fin\n");
    CHECK(contiene(c, "lat_intentar_push()"),
          "intentar con tipo debe generar lat_intentar_push()");
    CHECK(contiene(c, "lat_obj_es_instancia("),
          "atrapar con tipo debe generar lat_obj_es_instancia");
    CHECK(contiene(c, "\"Error\""),
          "atrapar con tipo Error debe referenciar la clase Error");
    CHECK(contiene(c, "setjmp("),
          "intentar debe generar setjmp()");
}

static void prueba_intentar_atrapar_finalmente() {
    // intentar / atrapar / finalmente
    std::string c = generar(
        "intentar\n"
        "    lanzar nuevo Error(\"x\")\n"
        "atrapar (e)\n"
        "    escribir(e)\n"
        "finalmente\n"
        "    escribir(\"limpieza\")\n"
        "fin\n");
    CHECK(contiene(c, "lat_intentar_push()"),
          "intentar/atrapar/finalmente debe generar lat_intentar_push()");
    CHECK(contiene(c, "lat_intentar_pop()"),
          "intentar/atrapar/finalmente debe generar lat_intentar_pop()");
    CHECK(contiene(c, "lat_obtener_excepcion()"),
          "atrapar debe generar lat_obtener_excepcion()");
    CHECK(contiene(c, "setjmp("),
          "intentar debe generar setjmp()");
}

static void prueba_intentar_solo_finalmente() {
    // intentar / finalmente (sin atrapar)
    std::string c = generar(
        "intentar\n"
        "    escribir(\"hola\")\n"
        "finalmente\n"
        "    escribir(\"limpieza\")\n"
        "fin\n");
    CHECK(contiene(c, "lat_intentar_push()"),
          "intentar/finalmente debe generar lat_intentar_push()");
    CHECK(contiene(c, "lat_intentar_pop()"),
          "intentar/finalmente debe generar lat_intentar_pop()");
    CHECK(contiene(c, "lat_escribir("),
          "intentar/finalmente cuerpo debe generar lat_escribir");
    CHECK(contiene(c, "setjmp("),
          "intentar debe generar setjmp()");
}

static void prueba_multiple_atrapas() {
    // intentar / atrapar (e: Error) / atrapar (e) / finalmente
    std::string c = generar(
        "intentar\n"
        "    lanzar nuevo Error(\"x\")\n"
        "atrapar (e: Error)\n"
        "    escribir(\"error\")\n"
        "atrapar (e)\n"
        "    escribir(\"otro\")\n"
        "finalmente\n"
        "    escribir(\"fin\")\n"
        "fin\n");
    CHECK(contiene(c, "lat_obj_es_instancia("),
          "primer atrapar con tipo debe generar lat_obj_es_instancia");
    CHECK(contiene(c, "} else if ("),
          "segundo atrapar debe generar else if");
    CHECK(contiene(c, "if (1) {"),
          "atrapar sin tipo debe generar if (1) {");
    CHECK(contiene(c, "setjmp("),
          "intentar debe generar setjmp()");
}

static void prueba_lanzar_no_exige_atrapar() {
    // Una funcion que lanza no debe exigir intentar/atrapar en el llamador
    // (todo es unchecked). El parser debe aceptar lanzar directamente.
    std::string c = generar(
        "funcion problema()\n"
        "    lanzar nuevo Error(\"fallo\")\n"
        "fin\n"
        "problema()\n");
    CHECK(contiene(c, "lat_lanzar("),
          "problema() debe generar lat_lanzar(...)");
    CHECK(contiene(c, "problema("),
          "llamar a problema() sin intentar/atrapar debe compilar");
}

int main() {
    prueba_lanzar_parser();
    prueba_intentar_atrapar_parser();
    prueba_intentar_atrapar_con_tipo();
    prueba_intentar_atrapar_finalmente();
    prueba_intentar_solo_finalmente();
    prueba_multiple_atrapas();
    prueba_lanzar_no_exige_atrapar();

    std::cout << "\nComprobaciones: " << g_checks
              << "   Fallos: " << g_fallos << std::endl;
    if (g_fallos == 0)
        std::cout << "TODAS LAS PRUEBAS DE EXCEPCIONES PASARON." << std::endl;
    return g_fallos == 0 ? 0 : 1;
}
