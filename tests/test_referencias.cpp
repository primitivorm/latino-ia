// test_referencias.cpp
//
// Pruebas del pase por referencia al estilo C++ en parámetros de función.
// Cubre: parser (AST con esReferencia/esReferenciaConst), análisis semántico
// (solo lectura de "const Tipo&" y argumentos lvalue) y generación de código C
// (LatValor* en la firma directa, desreferencia en lecturas/escrituras y "&"
// en el sitio de llamada).

#include <iostream>
#include <memory>
#include <sstream>
#include <string>

#include "analizador_semantico.h"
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

static bool contiene(const std::string& t, const std::string& sub) {
    return t.find(sub) != std::string::npos;
}

static std::unique_ptr<Programa> parsear(const std::string& src) {
    Lexer lexer(src);
    Parser parser(lexer);
    return parser.parse();
}

static bool analizar(const std::string& src, std::string& mensajes) {
    auto prog = parsear(src);
    if (!prog) { mensajes = "<error de sintaxis>"; return false; }
    std::ostringstream cap;
    std::streambuf* viejo = std::cerr.rdbuf(cap.rdbuf());
    AnalizadorSemantico sem;
    bool ok = sem.analizar(*prog);
    std::cerr.rdbuf(viejo);
    mensajes = cap.str();
    return ok;
}

static std::string generar(const std::string& src) {
    auto prog = parsear(src);
    if (!prog) return "<nullptr>";
    GeneradorC gen;
    return gen.generar(*prog);
}

static const FuncionDef* funcionDe(std::unique_ptr<Programa>& prog,
                                   const std::string& nombre) {
    for (auto& s : prog->sentencias)
        if (auto* f = dynamic_cast<FuncionDef*>(s.get()))
            if (f->nombre == nombre) return f;
    return nullptr;
}

int main() {
    // ------------------------------------------------------------------
    // Parser: "Tipo&" (referencia mutable)
    // ------------------------------------------------------------------
    {
        auto prog = parsear("fun intercambio(x : numero&, y : numero &)\n"
                            "    var temp = x\n"
                            "    x = y\n"
                            "    y = temp\n"
                            "fin\n");
        CHECK(prog != nullptr, "debe parsearse intercambio");
        if (prog) {
            const FuncionDef* f = funcionDe(prog, "intercambio");
            CHECK(f != nullptr, "funcion intercambio encontrada");
            if (f) {
                CHECK(f->parametros.size() == 2, "dos parametros");
                CHECK(f->parametros[0].nombre == "x", "p0 se llama x");
                CHECK(f->parametros[0].tipo == TipoAnotado::Numero, "p0 tipo numero");
                CHECK(f->parametros[0].esReferencia == true, "p0 es referencia");
                CHECK(f->parametros[0].esReferenciaConst == false,
                      "p0 no es referencia const");
                CHECK(f->parametros[1].nombre == "y", "p1 se llama y");
                CHECK(f->parametros[1].tipo == TipoAnotado::Numero, "p1 tipo numero");
                CHECK(f->parametros[1].esReferencia == true, "p1 es referencia");
                CHECK(f->parametros[1].esReferenciaConst == false,
                      "p1 no es referencia const");
            }
        }
    }

    // ------------------------------------------------------------------
    // Parser: "const Tipo&" (referencia de solo lectura)
    // ------------------------------------------------------------------
    {
        auto prog = parsear("fun leerSolo(x : const numero&)\n"
                            "    escribir(x)\n"
                            "fin\n");
        CHECK(prog != nullptr, "debe parsearse const Tipo&");
        if (prog) {
            const FuncionDef* f = funcionDe(prog, "leerSolo");
            CHECK(f != nullptr, "funcion leerSolo encontrada");
            if (f) {
                CHECK(f->parametros.size() == 1, "un parametro");
                CHECK(f->parametros[0].esReferencia == true, "es referencia");
                CHECK(f->parametros[0].esReferenciaConst == true,
                      "es const (solo lectura)");
            }
        }
    }

    // ------------------------------------------------------------------
    // Semantico: asignar a un "const Tipo&" es error
    // ------------------------------------------------------------------
    {
        std::string mensajes;
        bool ok = analizar("fun romper(x : const numero&)\n"
                           "    x = 5\n"
                           "fin\n", mensajes);
        CHECK(!ok, "asignar a const Tipo& debe ser error semantico");
    }

    // ------------------------------------------------------------------
    // Semantico: pasar un literal (no lvalue) a un parametro por referencia
    // ------------------------------------------------------------------
    {
        std::string mensajes;
        bool ok = analizar("fun intercambio(x : numero&, y : numero&)\n"
                           "    x = y\n"
                           "fin\n"
                           "intercambio(1, 2)\n", mensajes);
        CHECK(!ok, "pasar literales a parametro por referencia debe ser error");
    }

    // ------------------------------------------------------------------
    // Semantico: uso correcto no genera errores
    // ------------------------------------------------------------------
    {
        std::string mensajes;
        bool ok = analizar("fun intercambio(x : numero&, y : numero&)\n"
                           "    var temp = x\n"
                           "    x = y\n"
                           "    y = temp\n"
                           "fin\n"
                           "var a: numero = 2\n"
                           "var b: numero = 3\n"
                           "intercambio(a, b)\n", mensajes);
        CHECK(ok, "uso correcto de referencias no debe generar errores: " +
                      mensajes);
    }

    // ------------------------------------------------------------------
    // Codegen C: parametro por referencia es LatValor* en la firma directa
    // ------------------------------------------------------------------
    {
        std::string c = generar("fun intercambio(x : numero&, y : numero&)\n"
                                "    x = y\n"
                                "fin\n");
        CHECK(contiene(c, "LatValor* v_x"), "firma directa: v_x es LatValor*");
        CHECK(contiene(c, "LatValor* v_y"), "firma directa: v_y es LatValor*");
    }

    // ------------------------------------------------------------------
    // Codegen C: lectura y escritura atraviesan el alias (*v_x)
    // ------------------------------------------------------------------
    {
        std::string c = generar("fun intercambiar(x : numero&, y : numero&)\n"
                                "    x = y\n"
                                "fin\n");
        CHECK(contiene(c, "*v_x = *v_y"),
              "escritura lee/escribe a traves del alias");
    }

    // ------------------------------------------------------------------
    // Codegen C: la llamada pasa la direccion de la variable del llamador
    // ------------------------------------------------------------------
    {
        std::string c = generar("fun intercambio(x : numero&, y : numero&)\n"
                                "    x = y\n"
                                "fin\n"
                                "var a: numero = 2\n"
                                "var b: numero = 3\n"
                                "intercambio(a, b)\n");
        CHECK(contiene(c, "lat_fn_intercambio(&v_a, &v_b)"),
              "llamada pasa direcciones de las variables");
    }

    // ------------------------------------------------------------------
    // Codegen C: "const Tipo&" se lee desreferenciando
    // ------------------------------------------------------------------
    {
        std::string c = generar("fun soloLectura(x : const numero&)\n"
                                "    escribir(x)\n"
                                "fin\n");
        CHECK(contiene(c, "escribir(*v_x)"),
              "lectura de const Tipo& desreferencia el alias");
    }

    // ------------------------------------------------------------------
    // Parser: "&" solo se admite en parámetros de función (no en variables)
    // ------------------------------------------------------------------
    {
        auto prog = parsear("var x: numero& = 1\n");
        CHECK(prog == nullptr, "'Tipo&' en una variable debe ser error de sintaxis");
    }

    // ------------------------------------------------------------------
    // Semantico: referencias rechazadas en funciones anónimas y métodos
    // ------------------------------------------------------------------
    {
        std::string mensajes;
        bool ok = analizar("f = fun(x: numero&) ret x fin\n", mensajes);
        CHECK(!ok, "referencia en funcion anonima debe ser error semantico");
    }
    {
        std::string mensajes;
        bool ok = analizar("clase C\n"
                           "    fun m(x: numero&)\n"
                           "        ret x\n"
                           "    fin\n"
                           "fin\n", mensajes);
        CHECK(!ok, "referencia en metodo debe ser error semantico");
    }

    if (g_fallos == 0) {
        std::cout << "test_referencias: OK (" << g_checks << " comprobaciones)\n";
        return 0;
    }
    std::cerr << "test_referencias: " << g_fallos << " fallos de " << g_checks
              << " comprobaciones\n";
    return 1;
}
