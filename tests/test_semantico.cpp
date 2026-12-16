// test_semantico.cpp
//
// Pruebas unitarias del análisis semántico (Fase 4).

#include <iostream>
#include <memory>
#include <sstream>
#include <string>

#include "analizador_semantico.h"
#include "ast.h"
#include "lexer.h"
#include "parser.h"

// --- Framework mínimo de aserciones ---------------------------------------
static int g_fallos = 0;
static int g_checks = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    ++g_checks;                                                                \
    if (!(cond)) {                                                             \
      ++g_fallos;                                                              \
      std::cerr << "  FALLO [linea " << __LINE__ << "]: " << msg << "\n";      \
    }                                                                          \
  } while (0)

// Analiza el código y devuelve true si no hubo errores. Captura los mensajes
// de error (stderr) en `mensajes`.
static bool analizar(const std::string &src, std::string &mensajes) {
  Lexer lexer(src);
  Parser parser(lexer);
  auto prog = parser.parse();
  if (!prog) {
    mensajes = "<error de sintaxis>";
    return false;
  }
  std::ostringstream cap;
  std::streambuf *viejo = std::cerr.rdbuf(cap.rdbuf());
  AnalizadorSemantico sem;
  bool ok = sem.analizar(*prog);
  std::cerr.rdbuf(viejo);
  mensajes = cap.str();
  return ok;
}

static bool contiene(const std::string &t, const std::string &sub) {
  return t.find(sub) != std::string::npos;
}

// Comprueba que el análisis falla y que el mensaje contiene `fragmento`.
static void esperarError(const std::string &nombre, const std::string &src,
                         const std::string &fragmento) {
  std::string msg;
  bool ok = analizar(src, msg);
  CHECK(!ok, nombre << ": deberia fallar el analisis");
  CHECK(contiene(msg, fragmento), nombre << ": el mensaje deberia contener '"
                                         << fragmento << "' (fue: " << msg
                                         << ")");
}

// Comprueba que el análisis tiene éxito (sin errores).
static void esperarOK(const std::string &nombre, const std::string &src) {
  std::string msg;
  bool ok = analizar(src, msg);
  CHECK(ok, nombre << ": deberia pasar el analisis (errores: " << msg << ")");
}

// --- Pruebas ---------------------------------------------------------------

static void prueba_programa_valido() {
  esperarOK("valido", "nombre = \"Juan\"\n"
                      "edad = 30\n"
                      "escribir(nombre)\n"
                      "escribir(edad)\n");
}

static void prueba_variable_no_declarada() {
  esperarError("no_declarada", "escribir(x)\n", "variable no declarada 'x'");
}

static void prueba_constante_reasignada() {
  esperarError("constante",
               "PI = 3.14159\n"
               "PI = 3\n",
               "no se puede reasignar la constante 'PI'");
}

static void prueba_romper_fuera_de_bucle() {
  esperarError("romper", "romper\n", "'romper' fuera de un bucle");
}

static void prueba_romper_dentro_de_bucle_ok() {
  esperarOK("romper_ok", "desde (i = 0; i < 10; i++)\n"
                         "  si i == 5\n"
                         "    romper\n"
                         "  fin\n"
                         "fin\n");
}

static void prueba_para_rango_y_romper_ok() {
  esperarOK("para_rango",
            "para i en rango(5)\n"
            "  si i == 2\n"
            "    romper\n"
            "  fin\n"
            "fin\n"
            "escribir(i)\n");
}

static void prueba_retornar_fuera_de_funcion() {
  esperarError("retornar", "retornar 1\n", "'retornar' fuera de una función");
}

static void prueba_funcion_no_definida() {
  esperarError("no_definida", "foo(1, 2)\n", "función no definida 'foo'");
}

static void prueba_aridad_incorrecta() {
  esperarError("aridad",
               "fun sumar(a, b)\n"
               "  ret a + b\n"
               "fin\n"
               "sumar(1)\n",
               "espera 2 argumento(s), se pasaron 1");
}

static void prueba_aridad_correcta_ok() {
  esperarOK("aridad_ok", "fun sumar(a, b)\n"
                         "  ret a + b\n"
                         "fin\n"
                         "r = sumar(1, 2)\n"
                         "escribir(r)\n");
}

static void prueba_llamada_antes_de_definir_ok() {
  // Las funciones se "elevan" (hoisting): se pueden llamar antes de definirse.
  esperarOK("hoisting", "r = saluda()\n"
                        "fun saluda()\n"
                        "  ret \"hola\"\n"
                        "fin\n");
}

static void prueba_variadica_ok() {
  esperarOK("variadica_ok", "funcion f(a, b, ...)\n"
                            "  va = [...]\n"
                            "  ret a + b\n"
                            "fin\n"
                            "f(1, 2, 3, 4)\n");
}

static void prueba_varargs_fuera_de_variadica() {
  esperarError("varargs", "x = [...]\n",
               "'...' sólo es válido dentro de una función variádica");
}

static void prueba_funcion_redefinida() {
  esperarError("redefinida",
               "fun f()\n"
               "fin\n"
               "fun f()\n"
               "fin\n",
               "ya está definida");
}

static void prueba_parametro_duplicado() {
  esperarError("param_dup",
               "fun f(a, a)\n"
               "  ret a\n"
               "fin\n",
               "parámetro duplicado 'a'");
}

static void prueba_acceso_indice_variable_declarada() {
  esperarOK("indice_ok", "numeros = [1, 2, 3]\n"
                         "numeros[0] = 99\n"
                         "escribir(numeros[-1])\n");
}

static void prueba_acceso_indice_no_declarada() {
  esperarError("indice_no_decl", "lista[0] = 1\n",
               "variable no declarada 'lista'");
}

static void prueba_semantico_var_y_const() {
  esperarOK("var_reasignacion_ok", "var x = 10\n"
                                   "x = 20\n");

  esperarOK("var_sin_ini_ok", "var x\n"
                              "x = 30\n");

  esperarError("const_reasignacion_error",
               "const pi = 3.1416\n"
               "pi = 3\n",
               "no se puede reasignar la constante 'pi'");

  esperarError("const_mayus_reasignacion_error",
               "const PI = 3.14\n"
               "PI = 3\n",
               "no se puede reasignar la constante 'PI'");
}

static void prueba_semantico_global() {
  esperarOK("global_nivel_superior_ok", "global contador = 0\n"
                                        "escribir(contador)\n");

  esperarOK("global_funcion_nivel_superior_ok",
            "global fun cuadrado(x)\n"
            "  ret x * x\n"
            "fin\n"
            "escribir(cuadrado(3))\n");

  esperarOK("global_leida_y_escrita_dentro_de_funcion_ok",
            "global contador = 0\n"
            "funcion incrementar()\n"
            "    contador = contador + 1\n"
            "fin\n"
            "incrementar()\n");

  esperarError("global_dentro_de_funcion_error",
               "funcion mal()\n"
               "    global x = 1\n"
               "fin\n",
               "'global' solo puede usarse a nivel superior del módulo");

  esperarError("global_funcion_dentro_de_funcion_error",
               "funcion mal()\n"
               "    global fun x()\n"
               "      ret 1\n"
               "    fin\n"
               "fin\n",
               "'global' solo puede usarse a nivel superior del módulo");

  esperarError("global_dentro_de_metodo_error",
               "clase Contador\n"
               "    funcion metodo()\n"
               "        global x = 1\n"
               "    fin\n"
               "fin\n",
               "'global' solo puede usarse a nivel superior del módulo");
}

static void prueba_poo_nuevo_clase_ok() {
  esperarOK("poo_nuevo_ok",
            "clase Persona\n"
            "  funcion Persona(nombre)\n"
            "    este.nombre = nombre\n"
            "  fin\n"
            "fin\n"
            "persona = nuevo Persona(\"Ana\")\n");
}

static void prueba_poo_este_fuera_de_metodo() {
  esperarError("poo_este_fuera",
               "clase A\n"
               "  funcion A()\n"
               "  fin\n"
               "fin\n"
               "x = este\n",
               "'este' sólo puede usarse dentro de un método de instancia");
}

static void prueba_poo_nuevo_interfaz_error() {
  esperarError("poo_nuevo_interfaz",
               "interfaz I\n"
               "  funcion f()\n"
               "fin\n"
               "x = nuevo I()\n",
               "no se puede instanciar la interfaz 'I'");
}

static void prueba_poo_base_fuera_constructor() {
  esperarError("poo_base_fuera",
               "clase Padre\n"
               "  funcion Padre()\n"
               "  fin\n"
               "fin\n"
               "clase Hijo extiende Padre\n"
               "  funcion metodo()\n"
               "    base()\n"
               "  fin\n"
               "fin\n",
               "'base' sólo puede llamarse dentro de un constructor");
}

static void prueba_poo_nuevo_clase_abstracta_error() {
  esperarError("poo_nuevo_abstracta",
               "abstracto clase Figura\n"
               "  abstracto funcion area(): numero\n"
               "fin\n"
               "x = nuevo Figura()\n",
               "no se puede instanciar la clase abstracta 'Figura'");
}

// PLAN_POO.md (Reto 6 / 4.10): control de acceso "mejor esfuerzo" en
// compilación -- privado/protegido/publico sobre campos y métodos, cuando el
// tipo estático del objeto se puede determinar (nuevo Clase(), parámetro
// anotado, o última asignación "nombre = nuevo Clase(...)" vista en el mismo
// ámbito). Ver el hallazgo real de este plan (Fase 32.5): antes de esto,
// publico/privado/protegido se parseaban y guardaban pero nunca se hacían
// cumplir.
static void prueba_poo_acceso_privado_inline_error() {
  esperarError("poo_acceso_privado_inline",
               "clase A\n"
               "  privado x: numero\n"
               "  funcion A()\n"
               "    este.x = 1\n"
               "  fin\n"
               "fin\n"
               "y = nuevo A().x\n",
               "campo privado 'x' no accesible fuera de 'A'");
}

static void prueba_poo_acceso_privado_variable_error() {
  esperarError("poo_acceso_privado_variable",
               "clase A\n"
               "  privado x: numero\n"
               "  funcion A()\n"
               "    este.x = 1\n"
               "  fin\n"
               "fin\n"
               "a = nuevo A()\n"
               "y = a.x\n",
               "campo privado 'x' no accesible fuera de 'A'");
}

static void prueba_poo_acceso_privado_metodo_error() {
  esperarError("poo_acceso_privado_metodo",
               "clase A\n"
               "  privado funcion ayuda(): numero\n"
               "    retornar 1\n"
               "  fin\n"
               "fin\n"
               "a = nuevo A()\n"
               "y = a.ayuda()\n",
               "método privado 'ayuda' no accesible fuera de 'A'");
}

static void prueba_poo_acceso_privado_dentro_de_la_clase_ok() {
  esperarOK("poo_acceso_privado_dentro",
            "clase A\n"
            "  privado x: numero\n"
            "  funcion A()\n"
            "    este.x = 1\n"
            "  fin\n"
            "  publico funcion obtener(): numero\n"
            "    retornar este.x\n"
            "  fin\n"
            "fin\n"
            "a = nuevo A()\n"
            "escribir(a.obtener())\n");
}

static void prueba_poo_acceso_protegido_subclase_ok() {
  esperarOK("poo_acceso_protegido_subclase",
            "clase A\n"
            "  protegido x: numero\n"
            "  funcion A()\n"
            "    este.x = 1\n"
            "  fin\n"
            "fin\n"
            "clase B extiende A\n"
            "  publico funcion obtener(): numero\n"
            "    retornar este.x\n"
            "  fin\n"
            "fin\n"
            "b = nuevo B()\n"
            "escribir(b.obtener())\n");
}

static void prueba_poo_acceso_protegido_fuera_de_clase_error() {
  esperarError("poo_acceso_protegido_fuera",
               "clase A\n"
               "  protegido x: numero\n"
               "  funcion A()\n"
               "    este.x = 1\n"
               "  fin\n"
               "fin\n"
               "clase C\n"
               "  publico funcion tocar(a: A): numero\n"
               "    retornar a.x\n"
               "  fin\n"
               "fin\n",
               "campo protegido 'x' no accesible fuera de 'A' o sus subclases");
}

static void prueba_poo_acceso_publico_ok() {
  esperarOK("poo_acceso_publico",
            "clase A\n"
            "  publico x: numero\n"
            "  funcion A()\n"
            "    este.x = 1\n"
            "  fin\n"
            "fin\n"
            "a = nuevo A()\n"
            "escribir(a.x)\n");
}

static void prueba_poo_acceso_dinamico_sin_chequeo_ok() {
  // Sin anotación de tipo ni asignación literal "nuevo Clase()" visible: el
  // tipo estático de 'obj' no se puede determinar, así que el chequeo se
  // degrada sin error (misma filosofía que el resto del tipado gradual) --
  // el caso real se difiere a runtime (lat_obj_get / lat_obj_llamar_metodo).
  esperarOK("poo_acceso_dinamico_sin_chequeo",
            "clase A\n"
            "  privado x: numero\n"
            "  funcion A()\n"
            "    este.x = 1\n"
            "  fin\n"
            "fin\n"
            "funcion identidad(v)\n"
            "  retornar v\n"
            "fin\n"
            "a = identidad(nuevo A())\n"
            "y = a.x\n");
}

static void prueba_poo_acceso_reasignacion_limpia_hint_ok() {
  // "a" se reasigna a algo dinámico (retorno de una función, no un "nuevo"
  // literal): el hint de clase se borra en vez de seguir apuntando a 'A' --
  // sin esto, este caso reportaría (incorrectamente) un error.
  esperarOK("poo_acceso_reasignacion_limpia_hint",
            "clase A\n"
            "  privado x: numero\n"
            "  funcion A()\n"
            "    este.x = 1\n"
            "  fin\n"
            "fin\n"
            "funcion dinamico()\n"
            "  retornar nuevo A()\n"
            "fin\n"
            "a = nuevo A()\n"
            "a = dinamico()\n"
            "y = a.x\n");
}

static void prueba_poo_acceso_estructura_error() {
  esperarError("poo_acceso_estructura",
               "estructura Punto\n"
               "  privado x: numero\n"
               "  funcion Punto(x: numero)\n"
               "    este.x = x\n"
               "  fin\n"
               "fin\n"
               "p = nuevo Punto(1)\n"
               "y = p.x\n",
               "campo privado 'x' no accesible fuera de 'Punto'");
}

// PLAN_FFI.md (F4): tabla funcionesExternas, chequeo de "inseguro", aridad,
// tipo estático y colisión de nombres.

static void prueba_ffi_llamada_fuera_de_inseguro() {
  esperarError("ffi_fuera_de_inseguro",
               "externo\n"
               "    funcion abs(n: entero32): entero32\n"
               "fin\n"
               "r = abs(5)\n",
               "llamada a función externa 'abs' fuera de un bloque 'inseguro'");
}

static void prueba_ffi_llamada_en_bloque_inseguro_ok() {
  esperarOK("ffi_bloque_inseguro_ok",
            "externo\n"
            "    funcion abs(n: entero32): entero32\n"
            "fin\n"
            "inseguro\n"
            "    r = abs(5)\n"
            "    escribir(r)\n"
            "fin\n");
}

static void prueba_ffi_funcion_inseguro_ok() {
  esperarOK("ffi_funcion_inseguro_ok",
            "externo\n"
            "    funcion abs(n: entero32): entero32\n"
            "fin\n"
            "funcion inseguro usar_abs()\n"
            "    retornar abs(5)\n"
            "fin\n"
            "escribir(usar_abs())\n");
}

static void prueba_ffi_aridad_incorrecta() {
  esperarError("ffi_aridad",
               "externo\n"
               "    funcion abs(n: entero32): entero32\n"
               "fin\n"
               "inseguro\n"
               "    abs(1, 2)\n"
               "fin\n",
               "número de argumentos incorrecto para la función externa 'abs': se esperaban 1, se recibieron 2");
}

static void prueba_ffi_tipo_incompatible() {
  esperarError("ffi_tipo_incompatible",
               "externo\n"
               "    funcion abs(n: entero32): entero32\n"
               "fin\n"
               "inseguro\n"
               "    abs(\"cinco\")\n"
               "fin\n",
               "tipo incompatible: el argumento 1 de la función externa 'abs' espera 'entero32' pero se pasó un valor de tipo 'cadena'");
}

static void prueba_ffi_nulo_para_puntero_ok() {
  // "nulo" literal es un puntero nulo válido para un parámetro 'puntero'.
  esperarOK("ffi_nulo_para_puntero_ok",
            "externo\n"
            "    funcion free(p: puntero)\n"
            "fin\n"
            "inseguro\n"
            "    free(nulo)\n"
            "fin\n");
}

static void prueba_ffi_numero_para_puntero_error() {
  esperarError("ffi_numero_para_puntero",
               "externo\n"
               "    funcion free(p: puntero)\n"
               "fin\n"
               "inseguro\n"
               "    free(5)\n"
               "fin\n",
               "tipo incompatible: el argumento 1 de la función externa 'free' espera 'puntero' pero se pasó un valor de tipo 'numero'");
}

static void prueba_ffi_colision_funcion_luego_externo() {
  esperarError("ffi_colision_funcion_luego_externo",
               "funcion abs(n)\n"
               "    retornar n\n"
               "fin\n"
               "externo\n"
               "    funcion abs(n: entero32): entero32\n"
               "fin\n",
               "'abs' ya está declarada como función Latino");
}

static void prueba_ffi_colision_externo_luego_funcion() {
  esperarError("ffi_colision_externo_luego_funcion",
               "externo\n"
               "    funcion abs(n: entero32): entero32\n"
               "fin\n"
               "funcion abs(n)\n"
               "    retornar n\n"
               "fin\n",
               "'abs' ya está declarada como función externa");
}

static void prueba_ffi_colision_entre_externas() {
  esperarError("ffi_colision_entre_externas",
               "externo\n"
               "    funcion abs(n: entero32): entero32\n"
               "fin\n"
               "externo\n"
               "    funcion abs(n: entero64): entero64\n"
               "fin\n",
               "'abs' ya está declarada como función externa");
}

static void prueba_ir_a_etiqueta_ok() {
  esperarOK("ir_a_ok", "ir_a salto\n"
                       "escribir(1)\n"
                       "salto:\n"
                       "escribir(2)\n");
}

static void prueba_ir_alias_ok() {
  esperarOK("ir_alias_ok", "ir salto\n"
                           "salto:\n"
                           "escribir(1)\n");
}

static void prueba_ir_a_etiqueta_no_definida() {
  esperarError("ir_a_no_definida", "ir_a falta\n"
                                   "escribir(1)\n",
               "etiqueta no definida 'falta'");
}

static void prueba_ir_a_etiqueta_duplicada() {
  esperarError("ir_a_duplicada", "inicio:\n"
                                 "inicio:\n"
                                 "escribir(1)\n",
               "etiqueta duplicada 'inicio'");
}

static void prueba_argumentos_opcionales_y_defecto() {
  esperarOK("defecto_y_opcional_ok",
            "funcion f(a, b = 2, c?)\n"
            "    retornar a\n"
            "fin\n"
            "f(1)\n"
            "f(1, 3)\n"
            "f(1, 3, 4)\n"
            "funcion g(a, b = 2, ...)\n"
            "    retornar a\n"
            "fin\n"
            "g(1)\n"
            "g(1, 3, 4, 5)\n");
}

static void prueba_argumentos_opcionales_errores() {
  esperarError("menos_de_los_requeridos",
               "funcion f(a, b = 2)\n    retornar a\nfin\nf()\n",
               "espera 1..2 argumento(s), se pasaron 0");
  esperarError("mas_de_los_declarados",
               "funcion f(a, b = 2)\n    retornar a\nfin\nf(1, 2, 3)\n",
               "espera 1..2 argumento(s), se pasaron 3");
  esperarError("requerido_despues_de_opcional",
               "funcion f(a = 1, b)\n    retornar a\nfin\nf(1, 2)\n",
               "no puede ir después de un parámetro opcional");
  esperarError("opcional_por_referencia",
               "funcion f(a, b: numero& = 1)\n    retornar a\nfin\n",
               "no puede ser por referencia");
  esperarError("defecto_no_puede_usar_parametro",
               "funcion f(a, b = a)\n    retornar b\nfin\n",
               "no puede referirse al parámetro 'a'");
  esperarError("opcional_con_defecto",
               "funcion f(a? = 1)\n    retornar a\nfin\n",
               "no puede tener '?' y valor por defecto a la vez");
  esperarError("constructor_con_defecto",
               "clase C\n"
               "    fun C(x = 1)\n"
               "        este.x = x\n"
               "    fin\n"
               "fin\n"
               "c = nuevo C(1, 2)\n",
               "constructor de 'C' espera 0..1 argumento(s), se pasaron 2");
}

int main() {
  prueba_programa_valido();
  prueba_variable_no_declarada();
  prueba_constante_reasignada();
  prueba_romper_fuera_de_bucle();
  prueba_romper_dentro_de_bucle_ok();
  prueba_para_rango_y_romper_ok();
  prueba_retornar_fuera_de_funcion();
  prueba_funcion_no_definida();
  prueba_aridad_incorrecta();
  prueba_aridad_correcta_ok();
  prueba_llamada_antes_de_definir_ok();
  prueba_variadica_ok();
  prueba_varargs_fuera_de_variadica();
  prueba_funcion_redefinida();
  prueba_parametro_duplicado();
  prueba_acceso_indice_variable_declarada();
  prueba_acceso_indice_no_declarada();
  prueba_semantico_var_y_const();
  prueba_semantico_global();
  prueba_poo_nuevo_clase_ok();
  prueba_poo_este_fuera_de_metodo();
  prueba_poo_nuevo_interfaz_error();
  prueba_poo_base_fuera_constructor();
  prueba_poo_nuevo_clase_abstracta_error();
  prueba_poo_acceso_privado_inline_error();
  prueba_poo_acceso_privado_variable_error();
  prueba_poo_acceso_privado_metodo_error();
  prueba_poo_acceso_privado_dentro_de_la_clase_ok();
  prueba_poo_acceso_protegido_subclase_ok();
  prueba_poo_acceso_protegido_fuera_de_clase_error();
  prueba_poo_acceso_publico_ok();
  prueba_poo_acceso_dinamico_sin_chequeo_ok();
  prueba_poo_acceso_reasignacion_limpia_hint_ok();
  prueba_poo_acceso_estructura_error();
  prueba_ffi_llamada_fuera_de_inseguro();
  prueba_ffi_llamada_en_bloque_inseguro_ok();
  prueba_ffi_funcion_inseguro_ok();
  prueba_ffi_aridad_incorrecta();
  prueba_ffi_tipo_incompatible();
  prueba_ffi_nulo_para_puntero_ok();
  prueba_ffi_numero_para_puntero_error();
  prueba_ffi_colision_funcion_luego_externo();
  prueba_ffi_colision_externo_luego_funcion();
  prueba_ffi_colision_entre_externas();
  prueba_ir_a_etiqueta_ok();
  prueba_ir_alias_ok();
  prueba_ir_a_etiqueta_no_definida();
  prueba_ir_a_etiqueta_duplicada();
  prueba_argumentos_opcionales_y_defecto();
  prueba_argumentos_opcionales_errores();

  std::cout << "\nComprobaciones: " << g_checks << "   Fallos: " << g_fallos
            << std::endl;
  if (g_fallos == 0)
    std::cout << "TODAS LAS PRUEBAS DEL ANALISIS SEMANTICO PASARON."
              << std::endl;
  return g_fallos == 0 ? 0 : 1;
}
