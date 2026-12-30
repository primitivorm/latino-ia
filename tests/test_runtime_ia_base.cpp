// test_runtime_ia_base.cpp — PLAN_IA.md (IA1).
//
// Pruebas directas del runtime para los helpers de la base de IA: validación
// de tamaños/índices, multiplicación con desbordamiento, asignador alineado
// a 64 bytes, registro de bloques nuevos y errores capturables lanzados desde
// una librería nativa (ia.semilla). No mide fugas con Valgrind (eso hace
// tools/valgrind.sh); comprueba la semántica observable y que las cadenas de
// error formateadas respeten el contrato de lat_lanzar_error.

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>

extern "C" {
#include "latino.h"
#include "ia.h"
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

typedef void (*Accion)(void);

static LatValor g_valor;
static Accion g_accion = nullptr;
static int g_capturado = 0;
static char g_mensaje[512];

static void limpiar() {
    lat_liberar_todo();
    g_mensaje[0] = '\0';
    g_capturado = 0;
}

static void correr_accion() {
    if (g_accion) g_accion();
}

// Ejecuta una acción bajo un contexto de excepción nativo (mismo contrato que
// genera el codegen de intentar/atrapar) y guarda el mensaje capturado.
static void capturar(Accion accion) {
    g_capturado = 0;
    g_mensaje[0] = '\0';
    g_accion = accion;

    int indice = lat_intentar_push();
    if (indice < 0) {
        CHECK(false, "no se pudo empujar un contexto de intento");
        g_accion = nullptr;
        return;
    }
    if (setjmp(g_excepcion_buf[indice]) == 0) {
        correr_accion();
    } else {
        g_capturado = 1;
        LatValor e = lat_obtener_excepcion();
        char* s = lat_a_cadena(e);
        if (s) {
            std::snprintf(g_mensaje, sizeof(g_mensaje), "%s", s);
            std::free(s);
        }
    }
    lat_intentar_pop();
    g_accion = nullptr;
}

static void probar_error(Accion accion, const char* fragmento,
                         const char* descripcion) {
    capturar(accion);
    CHECK(g_capturado, descripcion << ": debe lanzar una excepción capturable");
    CHECK(std::strstr(g_mensaje, fragmento) != nullptr,
          descripcion << ": mensaje inesperado '" << g_mensaje << "'");
    lat_liberar_todo();
}

static void accion_tamanio() {
    (void)lat_numero_a_tamanio(g_valor, "prueba");
}

static void accion_multiplicar() {
    (void)lat_tamanio_multiplicar(static_cast<size_t>(-1) / 2 + 1, 2, "prueba");
}

static void accion_lanzar_error() {
    lat_lanzar_error("ruta\\n%s", "ok");
}

static void accion_ia_semilla() {
    (void)lat_ia_semilla(g_valor);
}

static void prueba_validacion_tamanios() {
    limpiar();
    CHECK(lat_numero_a_tamanio(lat_numero(0), "prueba") == 0,
          "cero es un tamaño válido");
    CHECK(lat_numero_a_tamanio(lat_numero(42), "prueba") == 42,
          "un entero positivo se convierte a size_t");
    CHECK(lat_numero_a_tamanio(lat_numero(1048576), "prueba") == 1048576,
          "un entero mayor se convierte exactamente");

    const int bits = static_cast<int>(sizeof(size_t) * 8);
    const double limite = std::ldexp(1.0, bits);
    CHECK(lat_numero_a_tamanio(lat_numero(limite / 2.0), "prueba") ==
              (static_cast<size_t>(1) << (bits - 1)),
          "2^(bits-1) cabe en size_t");

    g_valor = lat_cadena("12");
    probar_error(accion_tamanio, "prueba", "tipo no numérico");

    g_valor = lat_numero(-1);
    probar_error(accion_tamanio, "negativos", "número negativo");

    g_valor = lat_numero(1.5);
    probar_error(accion_tamanio, "entero", "número fraccionario");

    g_valor = lat_numero(std::numeric_limits<double>::quiet_NaN());
    probar_error(accion_tamanio, "finito", "NaN");

    g_valor = lat_numero(std::numeric_limits<double>::infinity());
    probar_error(accion_tamanio, "finito", "infinito positivo");

    g_valor = lat_numero(-std::numeric_limits<double>::infinity());
    probar_error(accion_tamanio, "finito", "infinito negativo");

    g_valor = lat_numero(limite);
    probar_error(accion_tamanio, "demasiado grande",
                 "valor igual a 2^bits no cabe en size_t");
}

static void prueba_multiplicar_tamanios() {
    limpiar();
    CHECK(lat_tamanio_multiplicar(3, 4, "prueba") == 12,
          "3 * 4 = 12");
    CHECK(lat_tamanio_multiplicar(0, static_cast<size_t>(-1), "prueba") == 0,
          "cero por cualquier tamaño es cero sin desbordar");
    CHECK(lat_tamanio_multiplicar(static_cast<size_t>(-1), 1, "prueba") ==
              static_cast<size_t>(-1),
          "SIZE_MAX * 1 cabe");
    probar_error(accion_multiplicar, "desborda", "multiplicación con overflow");
}

static void prueba_memoria_alineada() {
    const size_t tamanios[] = {0, 1, 17, 64, 100, 4096};
    for (size_t tam : tamanios) {
        unsigned char* p =
            static_cast<unsigned char*>(lat_memoria_alineada_reservar(tam));
        CHECK(p != nullptr, "reservar(" << tam << ") devuelve memoria");
        if (!p) continue;
        CHECK(reinterpret_cast<std::uintptr_t>(p) % LAT_ALINEACION_MEMORIA == 0,
              "reservar(" << tam << ") está alineado a 64 bytes");
        const size_t aEscribir = tam == 0 ? 1 : tam;
        std::memset(p, 0xA5, aEscribir);
        CHECK(p[0] == 0xA5 && p[aEscribir - 1] == 0xA5,
              "la memoria alineada es escribible");
        lat_memoria_alineada_liberar(p);
    }
    lat_memoria_alineada_liberar(nullptr);  // debe ser seguro
}

static void prueba_bloque_nuevo() {
    limpiar();
    const size_t base = lat_registro_cantidad();
    unsigned char* bloque =
        static_cast<unsigned char*>(lat_bloque_nuevo(32, LAT_BLOQUE_MODULO));
    CHECK(bloque != nullptr, "lat_bloque_nuevo reserva memoria");
    CHECK(lat_registro_cantidad() == base + 1,
          "lat_bloque_nuevo registra una única entrada");
    bool ceros = true;
    for (size_t i = 0; i < 32; ++i)
        if (bloque[i] != 0) ceros = false;
    CHECK(ceros, "lat_bloque_nuevo inicializa el bloque a cero");

    // Un bloque sin raíces se libera en el siguiente barrido; LAT_BLOQUE_MODULO
    // usa la liberación genérica free(ptr), igual que los bloques futuros de IA.
    LatValor* sinRaices = nullptr;
    lat_raices_empujar(&sinRaices, 0);
    lat_recoger(lat_nulo());
    lat_raices_sacar();
    CHECK(lat_registro_cantidad() == base,
          "lat_bloque_nuevo sigue el patrón de barrido del GC");
}

static void prueba_lanzar_error_formateado() {
    limpiar();
    capturar(accion_lanzar_error);
    CHECK(g_capturado, "lat_lanzar_error lanza una excepción capturable");
    CHECK(std::strcmp(g_mensaje, "ruta\\nok") == 0,
          "lat_lanzar_error formatea sin procesar escapes: '" << g_mensaje << "'");
    lat_liberar_todo();
}

static void prueba_ia_semilla() {
    limpiar();
    g_valor = lat_numero(7);
    capturar(accion_ia_semilla);
    CHECK(!g_capturado, "ia.semilla(7) no debe lanzar");
    CHECK(g_mensaje[0] == '\0', "ia.semilla(7) no deja mensaje de error");

    g_valor = lat_numero(-1);
    probar_error(accion_ia_semilla, "ia.semilla",
                 "ia.semilla(-1) incluye el contexto");
    // El mensaje de contexto también debe explicar el motivo.
    g_valor = lat_numero(-1);
    capturar(accion_ia_semilla);
    CHECK(g_capturado && std::strstr(g_mensaje, "negativos") != nullptr,
          "ia.semilla(-1) explica que no se admiten negativos");
    lat_liberar_todo();
}

int main() {
    prueba_validacion_tamanios();
    prueba_multiplicar_tamanios();
    prueba_memoria_alineada();
    prueba_bloque_nuevo();
    prueba_lanzar_error_formateado();
    prueba_ia_semilla();

    std::cout << "Comprobaciones: " << g_checks << "  Fallos: " << g_fallos
              << "\n";
    if (g_fallos == 0)
        std::cout << "TODAS LAS PRUEBAS DE LA BASE IA DEL RUNTIME PASARON.\n";
    return g_fallos == 0 ? 0 : 1;
}
