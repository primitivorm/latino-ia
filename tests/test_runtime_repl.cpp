// Pruebas de la barrera de recuperacion de errores fatales (PLAN_REPL.md, R0).

#include <cstring>
#include <iostream>

extern "C" {
#include "latino.h"
}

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

typedef void (*AccionError)(void);

static int ejecutar_con_barrera(AccionError accion) {
    lat_repl_entrar();
    volatile int salto = setjmp(*lat_repl_buffer());
    if (salto == 0) {
        accion();
        lat_repl_salir();
        return 0;
    }

    lat_repl_restaurar();
    return 1;
}

static void error_division_cero(void) {
    lat_dividir(lat_numero(1), lat_numero(0));
}

static void error_indice(void) {
    LatValor lista = lat_lista_de(1, lat_numero(1));
    lat_obtener_indice(lista, lat_numero(2));
}

static void error_tipo(void) {
    lat_verificar_tipo(lat_numero(1), LAT_CADENA, "texto", 1);
}

static void error_ffi_tipo(void) {
    lat_ffi_verificar_tipo(lat_numero(1), LAT_CADENA, "strlen", 1);
}

static void error_lanzar_sin_atrapar(void) {
    lat_lanzar(lat_cadena("fallo"));
}

static void error_lat_error(void) {
    lat_error(lat_cadena("fallo"));
}

static void error_con_marcos_nuevos(void) {
    LatValor dentro = lat_cadena("dentro");
    LatValor* raices[] = {&dentro};
    lat_raices_empujar(raices, 1);
    lat_raices_empujar_temporal(&dentro);
    lat_dividir(lat_numero(1), lat_numero(0));
}

static void limpiar(void) {
    lat_liberar_todo();
}

static void prueba_caminos_fatales_recuperables() {
    limpiar();
    CHECK(!lat_repl_activo(), "la barrera empieza desactivada");

    CHECK(ejecutar_con_barrera(error_division_cero) == 1,
          "division entre cero recupera");
    CHECK(!lat_repl_activo(), "division entre cero desactiva la barrera");
    CHECK(ejecutar_con_barrera(error_indice) == 1,
          "indice invalido recupera");
    CHECK(ejecutar_con_barrera(error_tipo) == 1,
          "verificacion de tipo recupera");
    CHECK(ejecutar_con_barrera(error_ffi_tipo) == 1,
          "verificacion FFI recupera");
    CHECK(ejecutar_con_barrera(error_lanzar_sin_atrapar) == 1,
          "lanzar sin atrapar recupera");
    CHECK(ejecutar_con_barrera(error_lat_error) == 1,
          "lat_error recupera");

    CHECK(lat_numero(2).como.numero == 2,
          "la sesion sigue operativa despues de los errores");
}

static void prueba_raices_y_temporales_se_restauran() {
    limpiar();
    size_t base = lat_registro_cantidad();
    LatValor sobreviviente = lat_cadena("sobreviviente");
    LatValor temporal = lat_cadena("temporal");
    LatValor* raices[] = {&sobreviviente};

    lat_raices_empujar(raices, 1);
    lat_raices_empujar_temporal(&temporal);
    CHECK(lat_registro_cantidad() == base + 2,
          "los valores previos a la barrera estan registrados");

    CHECK(ejecutar_con_barrera(error_con_marcos_nuevos) == 1,
          "el error dentro de marcos nuevos recupera");
    CHECK(lat_registro_cantidad() == base + 3,
          "el bloque creado dentro del marco abandonado queda pendiente de barrido");

    lat_raices_sacar_temporal();
    lat_recoger(lat_nulo());
    CHECK(lat_registro_cantidad() == base + 1,
          "el bloque abandonado se recolecta y la raiz previa sobrevive");
    lat_raices_sacar();
}

static void prueba_excepciones_se_restauran() {
    limpiar();
    int indice = lat_intentar_push();
    CHECK(indice == 0, "se instala un contexto de excepcion previo");

    volatile int salto = setjmp(g_excepcion_buf[indice]);
    if (salto == 0) {
        lat_lanzar(lat_cadena("pendiente"));
    }

    LatValor pendiente = lat_obtener_excepcion();
    CHECK(pendiente.tipo == LAT_CADENA &&
              std::strcmp(pendiente.como.cadena, "pendiente") == 0,
          "el valor de excepcion previo queda visible");

    CHECK(ejecutar_con_barrera(error_division_cero) == 1,
          "un error fatal puede ocurrir con un contexto previo");
    CHECK(g_excepcion_tope == 0,
          "la profundidad de excepciones se restaura");
    pendiente = lat_obtener_excepcion();
    CHECK(pendiente.tipo == LAT_CADENA &&
              std::strcmp(pendiente.como.cadena, "pendiente") == 0,
          "el valor de excepcion se restaura");

    lat_intentar_pop();
    CHECK(g_excepcion_tope == -1,
          "el contexto previo puede cerrarse normalmente");
}

int main() {
    prueba_caminos_fatales_recuperables();
    prueba_raices_y_temporales_se_restauran();
    prueba_excepciones_se_restauran();
    limpiar();

    std::cout << "Comprobaciones: " << g_checks << "  Fallos: " << g_fallos << "\n";
    if (g_fallos == 0)
        std::cout << "TODAS LAS PRUEBAS DE RECUPERACION DEL RUNTIME PASARON.\n";
    return g_fallos == 0 ? 0 : 1;
}
