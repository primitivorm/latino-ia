// test_codegen.cpp
//
// Pruebas unitarias de la generación de código C (Fase 5). Comprueban que el
// código C emitido contiene los fragmentos esperados (no compila ni ejecuta;
// eso se valida en las pruebas de extremo a extremo).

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

// El retorno ya no es "return expr;" directo: se materializa en un temporal
// que se recoge antes de abandonar el marco de raíces. Comprueba ese patrón
// sin depender del número de temporal asignado.
static bool contieneRetornoDe(const std::string& c, const std::string& expr) {
    const std::string agno = " = " + expr + ";";
    size_t pos = c.find(agno);
    while (pos != std::string::npos) {
        size_t inicio = c.rfind('\n', pos) + 1;
        size_t fin = c.find('\n', pos);
        std::string linea = c.substr(inicio, fin - inicio);
        size_t s = linea.find("LatValor ");
        if (s != std::string::npos) {
            s += 9;
            size_t e = linea.find(" =", s);
            if (e != std::string::npos) {
                std::string tmp = linea.substr(s, e - s);
                if (c.find("lat_recoger(" + tmp + ");") != std::string::npos &&
                    c.find("return " + tmp + ";") != std::string::npos)
                    return true;
            }
        }
        pos = c.find(agno, pos + 1);
    }
    return false;
}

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

static void prueba_estructura_basica() {
    std::string c = generar("escribir(\"hola mundo\")\n");
    CHECK(contiene(c, "#include \"latino.h\""), "include del runtime");
    CHECK(contiene(c, "int main(int argc, char *argv[]) {"), "funcion main");
    CHECK(contiene(c, "lat_escribir(lat_cadena(\"hola mundo\"))"), "llamada a escribir");
}

static void prueba_aritmetica_precedencia() {
    esperar("aritmetica", "x = 1 + 2 * 3\n",
            "v_x = lat_sumar(lat_numero(1), lat_multiplicar(lat_numero(2), lat_numero(3)));");
}

static void prueba_si() {
    std::string src =
        "edad = 18\n"
        "si edad >= 18\n"
        "  escribir(\"mayor\")\n"
        "sino\n"
        "  escribir(\"menor\")\n"
        "fin\n";
    std::string c = generar(src);
    CHECK(contiene(c, "if (lat_es_verdadero(lat_mayor_igual(v_edad, lat_numero(18)))) {"),
          "condicion del si");
    CHECK(contiene(c, "} else {"), "rama sino");
}

static void prueba_desde() {
    std::string src =
        "desde (i = 0; i <= 10; i++)\n"
        "  escribir(i)\n"
        "fin\n";
    std::string c = generar(src);
    CHECK(contiene(c, "v_i = lat_numero(0);"), "inicializacion");
    CHECK(contiene(c, "while (lat_es_verdadero(lat_menor_igual(v_i, lat_numero(10)))) {"),
          "condicion del bucle");
    CHECK(contiene(c, "(v_i = lat_sumar(v_i, lat_numero(1)));"), "incremento");
}

static void prueba_para_rango() {
    std::string c = generar(
        "para i en rango(5)\n"
        "  escribir(i)\n"
        "fin\n");
    CHECK(contiene(c, "lat_rango(1,"), "rango debe mapearse a su constructor runtime");
    CHECK(contiene(c, "lat_rango_inicio(") && contiene(c, "lat_rango_contiene(") &&
              contiene(c, "lat_rango_siguiente("),
          "para debe generar iteración lazy del rango");
    CHECK(contiene(c, "v_i = "), "la variable de iteración debe recibir cada elemento");
}

static void prueba_funcion() {
    std::string src =
        "fun sumar(a, b)\n"
        "  ret a + b\n"
        "fin\n"
        "r = sumar(2, 3)\n";
    std::string c = generar(src);
    CHECK(contiene(c, "static LatValor lat_fn_sumar(LatValor, LatValor);"),
          "prototipo");
    CHECK(contiene(c, "static LatValor lat_fn_sumar(LatValor v_a, LatValor v_b) {"),
          "definicion");
    CHECK(contieneRetornoDe(c, "lat_sumar(v_a, v_b)"), "cuerpo del retorno");
    CHECK(contiene(c, "v_r = lat_fn_sumar(lat_numero(2), lat_numero(3));"), "llamada");
}

static void prueba_funcion_principal_recibe_argumentos() {
    std::string c = generar(
        "funcion principal(argc, argv)\n"
        "  poner(argc)\n"
        "  poner(argv)\n"
        "fin\n");
    CHECK(contiene(c, "#include \"libs/sis.h\""),
          "principal debe incluir la interfaz de argumentos de sis");
    CHECK(contiene(c, "lat_fn_principal(lat_numero(argc - 1), lat_sis_args());"),
          "main debe pasar argc sin argv[0] y la lista de argumentos");
}

static void prueba_alias_inicio_sin_argumentos() {
    std::string c = generar(
        "funcion inicio()\n"
        "  poner(\"inicio\")\n"
        "fin\n");
    CHECK(contiene(c, "lat_fn_inicio();"),
          "inicio debe funcionar como alias de principal sin parámetros");
}

static void prueba_funcion_variadica() {
    std::string src =
        "funcion f(a, ...)\n"
        "  va = [...]\n"
        "fin\n"
        "f(1, 2, 3)\n";
    std::string c = generar(src);
    CHECK(contiene(c, "static LatValor lat_fn_f(LatValor v_a, LatValor lat_resto) {"),
          "firma variadica");
    CHECK(contiene(c, "v_va = lat_resto;"), "[...] -> lat_resto");
    CHECK(contiene(c, "lat_fn_f(lat_numero(1), lat_lista_de(2, lat_numero(2), lat_numero(3)))"),
          "empaquetado de varargs en la llamada");
}

static void prueba_poo_gen_metodo() {
    std::string src =
        "clase Persona\n"
        "  funcion saludar()\n"
        "    escribir(este.nombre)\n"
        "  fin\n"
        "fin\n"
        "p = nuevo Persona()\n"
        "p.saludar()\n";
    std::string c = generar(src);
    CHECK(contiene(c, "\"saludar\", lat_funcion_nueva(lat_fn_modulo_Persona_saludar));"),
          "registro de método en la instancia");
    CHECK(contiene(c, "lat_obj_llamar_metodo(v_p, \"saludar\", 0)"),
          "llamada de método de objeto");
}

static void prueba_lista_y_diccionario() {
    esperar("lista", "n = [1, 2, 3]\n",
            "lat_lista_de(3, lat_numero(1), lat_numero(2), lat_numero(3))");
    esperar("dic", "d = { \"a\": 1, \"b\": 2 }\n",
            "lat_dic_de(2, lat_cadena(\"a\"), lat_numero(1), lat_cadena(\"b\"), lat_numero(2))");
}

static void prueba_indices() {
    esperar("indice_neg", "n = [1, 2, 3]\nescribir(n[-1])\n",
            "lat_obtener_indice(v_n, lat_negar(lat_numero(1)))");
    esperar("asignar_indice", "n = [1, 2, 3]\nn[0] = 99\n",
            "lat_asignar_indice(v_n, lat_numero(0), lat_numero(99));");
    esperar("indice_cadena", "s = \"hola\"\nescribir(s[0])\n",
            "lat_obtener_indice(v_s, lat_numero(0))");
    esperar("asignar_indice_cadena", "s = \"hola\"\ns[0] = \"H\"\n",
            "lat_asignar_indice(v_s, lat_numero(0), lat_cadena(\"H\"));");
}

static void prueba_ternario() {
    esperar("ternario", "m = (x < 0) ? \"neg\" : \"pos\"\n",
            "(lat_es_verdadero(lat_menor(v_x, lat_numero(0))) ? lat_cadena(\"neg\") : lat_cadena(\"pos\"))");
}

static void prueba_repetir() {
    std::string src = "i = 0\nrepetir\n  i++\nhasta i == 10\n";
    std::string c = generar(src);
    CHECK(contiene(c, "do {"), "do");
    CHECK(contiene(c, "} while (!lat_es_verdadero(lat_igual(v_i, lat_numero(10))));"),
          "condicion hasta negada");
}

static void prueba_elegir() {
    std::string src =
        "c = 1\n"
        "elegir(c)\n"
        "  caso 1:\n"
        "    escribir(\"uno\")\n"
        "  defecto:\n"
        "    escribir(\"otro\")\n"
        "fin\n";
    std::string c = generar(src);
    CHECK(contiene(c, "lat_igual("), "comparacion de caso");
    CHECK(contiene(c, "} else {"), "rama defecto");
}

static void prueba_asignacion_multiple() {
    std::string c = generar("a, b = 1, 2\n");
    CHECK(contiene(c, "LatValor _t0 = lat_numero(1);"), "temporal 0");
    CHECK(contiene(c, "LatValor _t1 = lat_numero(2);"), "temporal 1");
    CHECK(contiene(c, "v_a = _t0;") && contiene(c, "v_b = _t1;"), "asignaciones");
}

// Múltiples valores de retorno al estilo Go: "retornar 1, 2" empaqueta en una
// lista y una asignación múltiple "a, b = f()" la desempaqueta.
static void prueba_retornos_multiplos() {
    // Varios retornos: debe empaquetarse en lat_lista_de_args.
    std::string c = generar("funcion f()\n    retornar 1, 2\nfin\n");
    CHECK(c.find(" = lat_lista_de_args(2,") != std::string::npos,
          "varios retornos empaquetados");

    // Un solo retorno: no debe envolverse en una lista.
    c = generar("funcion g()\n    retornar 5\nfin\n");
    CHECK(contieneRetornoDe(c, "lat_numero(5)"), "un solo retorno sin envolver");
    CHECK(!contiene(c, "lat_lista_de_args"), "un solo retorno no usa lista");

    // Retornar sin valor: lat_nulo().
    c = generar("funcion h()\n    retornar\nfin\n");
    CHECK(contieneRetornoDe(c, "lat_nulo()"), "retornar sin valor");

    // Asignación múltiple desde una llamada: se usa lat_desempaquetar_elem.
    c = generar("a, b = f()\n");
    CHECK(contiene(c, "lat_desempaquetar_elem("), "desempaquetado de llamada");
    CHECK(contiene(c, "lat_desempaquetar_elem(_t0, 0)") &&
              contiene(c, "lat_desempaquetar_elem(_t0, 1)"),
          "desempaquetado en ambos destinos");
}

// Hallazgo real (auditoría de input/, ver PLAN_BASE.md/PLAN_MODULOS.md): una
// variable/constante de nivel superior referenciada desde una función
// definida a nivel superior no compilaba -- se declaraba como LOCAL de
// main(), invisible para cualquier función. Debe declararse como una
// variable de nivel de archivo (global de C, con "static") ANTES de las
// definiciones de función, no como local dentro de main().
static void prueba_variable_de_nivel_superior_visible_en_funcion() {
    std::string src =
        "const PI = 3.14159\n"
        "funcion area_circulo(radio)\n"
        "    retornar PI * radio * radio\n"
        "fin\n"
        "escribir(area_circulo(3))\n";
    std::string c = generar(src);
    CHECK(contiene(c, "static LatValor v_PI;"),
          "PI debe declararse como variable de nivel de archivo, no local de "
          "main\n--- generado ---\n" << c);
    CHECK(!contiene(c, "LatValor v_PI = lat_nulo();"),
          "no debe quedar ninguna declaración local (con inicializador) para "
          "PI dentro de main\n--- generado ---\n" << c);
    CHECK(contiene(c, "lat_multiplicar(lat_multiplicar(v_PI, v_radio), v_radio)"),
          "la función debe poder leer la variable de nivel superior por su "
          "nombre real\n--- generado ---\n" << c);
}

// "global": a diferencia de una variable de nivel superior sin la palabra
// clave (prueba anterior), una asignación DENTRO de la función a un nombre
// declarado "global" no debe generar ninguna declaración local -- eso
// forzaría un sombreado que ocultaría la variable real (ver ast.h,
// Asignacion::esGlobal, y GeneradorC::genFuncion).
static void prueba_global_mutable_dentro_de_funcion() {
    std::string src =
        "global contador = 0\n"
        "funcion incrementar()\n"
        "    contador = contador + 1\n"
        "fin\n"
        "incrementar()\n";
    std::string c = generar(src);
    CHECK(contiene(c, "static LatValor v_contador;"),
          "contador debe declararse como variable de nivel de archivo\n"
          "--- generado ---\n" << c);
    CHECK(!contiene(c, "LatValor v_contador = lat_nulo();"),
          "no debe declararse ninguna local (sombra) para 'contador' dentro "
          "de incrementar()\n--- generado ---\n" << c);
}

static void prueba_enumeradores() {
    // Primero se declara el enumerador, luego se usan sus miembros.
    std::string srcDecl = "enum DiasDeLaSemana:\n    Lunes,\n    Martes\nfin\n";

    // Acceso a miembro de enumerador: DiasDeLaSemana.Lunes
    std::string c = generar(srcDecl + "escribir(DiasDeLaSemana.Lunes)\n");
    CHECK(contiene(c, "lat_enum_obtener(\"DiasDeLaSemana\", \"Lunes\")"),
          "enum miembro debe generar lat_enum_obtener\n--- generado ---\n" << c);

    // enum.valores(Tipo)
    c = generar(srcDecl + "escribir(enum.valores(DiasDeLaSemana))\n");
    CHECK(contiene(c, "lat_enum_valores(\"DiasDeLaSemana\")"),
          "enum.valores debe generar lat_enum_valores\n--- generado ---\n" << c);

    // Registro de miembros al inicio de main
    c = generar(srcDecl);
    CHECK(contiene(c, "lat_enum_agregar_miembro(\"DiasDeLaSemana\", \"Lunes\", 0);"),
          "miembro por defecto debe registrar valor 0\n--- generado ---\n" << c);
    CHECK(contiene(c, "lat_enum_agregar_miembro(\"DiasDeLaSemana\", \"Martes\", 1);"),
          "miembro por defecto debe registrar valor 1\n--- generado ---\n" << c);

    // Valor personalizado
    c = generar("enum Meses:\n    Marzo = 3\nfin\nescribir(Meses.Marzo)\n");
    CHECK(contiene(c, "lat_enum_agregar_miembro(\"Meses\", \"Marzo\", 3);"),
          "valor personalizado debe registrar el valor dado\n--- generado ---\n" << c);
}

static void prueba_argumentos_opcionales_y_defecto() {
    std::string src =
        "funcion f(a, b = 7, c?)\n"
        "    retornar a\n"
        "fin\n"
        "escribir(f(1))\n"
        "h = f\n"
        "escribir(h(1))\n"
        "g = fun(x, y = 10) retornar x fin\n"
        "escribir(g(1))\n"
        "clase K\n"
        "    fun K(x = 4)\n"
        "        este.x = x\n"
        "    fin\n"
        "    fun suma(a, b = 3)\n"
        "        retornar a\n"
        "    fin\n"
        "    estatico funcion crear(x = 9)\n"
        "        retornar x\n"
        "    fin\n"
        "fin\n"
        "k = nuevo K()\n"
        "escribir(k.suma(1))\n"
        "escribir(K.crear())\n";
    std::string c = generar(src);

    CHECK(contiene(c, "lat_fn_f(lat_numero(1), lat_numero(7), lat_nulo())"),
          "los argumentos ausentes de una funcion nombrada se completan en el sitio "
          "de llamada (`?` -> nulo)\n--- generado ---\n" << c);
    CHECK(contiene(c, "lat_fn_modulo_f(int nargs") &&
              contiene(c, "v_b = lat_numero(7);"),
          "el wrapper de una funcion usada como valor aplica el mismo default "
          "que la llamada directa\n--- generado ---\n" << c);
    CHECK(contiene(c, "if (nargs > 1) {") && contiene(c, "v_y = lat_numero(10);"),
          "el default de una funcion anonima se evalua dentro del callee\n"
          "--- generado ---\n" << c);
    CHECK(contiene(c, "lat_obj_llamar_metodo(v_k, \"suma\", 1, lat_numero(1))"),
          "la llamada dinamica a metodo no interpola defaults: los aplica el wrapper "
          "de la clase concreta\n--- generado ---\n" << c);
    CHECK(contiene(c, "lat_fn_K_crear(1, _t"),
          "la llamada a metodo estatico empaqueta el default en el sitio de llamada\n"
          "--- generado ---\n" << c);
    CHECK(contiene(c, "lat_fn_K_K(") && contiene(c, "lat_numero(4)"),
          "el constructor recibe el default del parametro omitido\n--- generado ---\n" << c);
}

int main() {
    prueba_estructura_basica();
    prueba_aritmetica_precedencia();
    prueba_si();
    prueba_desde();
    prueba_para_rango();
    prueba_funcion();
    prueba_funcion_principal_recibe_argumentos();
    prueba_alias_inicio_sin_argumentos();
    prueba_funcion_variadica();
    prueba_poo_gen_metodo();
    prueba_lista_y_diccionario();
    prueba_indices();
    prueba_ternario();
    prueba_repetir();
    prueba_elegir();
    prueba_asignacion_multiple();
    prueba_retornos_multiplos();
    prueba_variable_de_nivel_superior_visible_en_funcion();
    prueba_global_mutable_dentro_de_funcion();
    prueba_enumeradores();
    prueba_argumentos_opcionales_y_defecto();

    std::cout << "\nComprobaciones: " << g_checks
              << "   Fallos: " << g_fallos << std::endl;
    if (g_fallos == 0)
        std::cout << "TODAS LAS PRUEBAS DE GENERACION DE CODIGO PASARON." << std::endl;
    return g_fallos == 0 ? 0 : 1;
}
