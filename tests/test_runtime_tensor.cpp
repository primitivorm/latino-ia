// test_runtime_tensor.cpp — PLAN_IA.md (IA3).
//
// Pruebas directas del runtime para el tipo nativo LatTensor: registro en el
// GC (una entrada por tensor, no por elemento), marca recursiva de vistas a
// través de `base`, liberación solo del buffer del propietario, alineación a
// 64 bytes, `tipo()`, `acadena()` compacto, verdad lógica, `longitud` y
// errores capturables. Las operaciones de la librería se cubren en
// test_lib_tensor.cpp.

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <string>

extern "C" {
#include "latino.h"
#include "libs/tensor.h"
#include "libs/ia.h"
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

static bool g_capturado = false;
static std::string g_mensaje;

static void capturar(const std::function<void()>& accion) {
    g_capturado = false;
    g_mensaje.clear();
    int indice = lat_intentar_push();
    if (indice < 0) {
        CHECK(false, "no se pudo empujar un contexto de intento");
        return;
    }
    if (setjmp(g_excepcion_buf[indice]) == 0) {
        accion();
    } else {
        g_capturado = true;
        char* s = lat_a_cadena(lat_obtener_excepcion());
        if (s) {
            g_mensaje = s;
            std::free(s);
        }
    }
    lat_intentar_pop();
}

static void probar_error(const std::function<void()>& accion,
                         const char* fragmento, const char* descripcion) {
    capturar(accion);
    CHECK(g_capturado, descripcion << ": debe lanzar una excepcion capturable");
    if (g_capturado) {
        CHECK(g_mensaje.find(fragmento) != std::string::npos,
              descripcion << ": mensaje inesperado '" << g_mensaje
                          << "' (se esperaba fragmento '" << fragmento << "')");
    }
}

static std::string a_std_string(LatValor v) {
    char* s = lat_a_cadena(v);
    std::string r = s ? s : "";
    std::free(s);
    return r;
}

static void limpiar() {
    lat_liberar_todo();
    g_capturado = false;
    g_mensaje.clear();
}

static LatValor forma2(double a, double b) {
    return lat_lista_de(2, lat_numero(a), lat_numero(b));
}

// ---------------------------------------------------------------------------
// Tipo, verdad lógica, longitud y resumen compacto
// ---------------------------------------------------------------------------
static void prueba_tipo_y_cadena() {
    limpiar();
    LatValor t = lat_tensor_crear(forma2(2, 3), lat_cadena("f32"));
    CHECK(t.tipo == LAT_TENSOR && t.como.tensor != nullptr,
          "crear devuelve LAT_TENSOR con puntero");

    LatValor tp = lat_tipo(t);
    CHECK(tp.tipo == LAT_CADENA && std::string(tp.como.cadena) == "tensor",
          "tipo(tensor) es 'tensor'");
    CHECK(a_std_string(lat_tipo(lat_numero(1))) == "numero",
          "tipo(numero) no cambia");
    CHECK(a_std_string(t) == "<tensor f32 [2, 3]>",
          "acadena muestra el resumen compacto");
    CHECK(lat_longitud(t).tipo == LAT_NUMERO &&
              lat_longitud(t).como.numero == 6.0,
          "lat_longitud devuelve el total de elementos");
    CHECK(lat_es_verdadero(t) == 1, "un tensor no vacio es verdadero");

    LatValor t64 = lat_tensor_ceros(forma2(1, 2), lat_cadena("f64"));
    CHECK(a_std_string(t64) == "<tensor f64 [1, 2]>", "resumen f64");
    LatValor ti32 = lat_tensor_llena(forma2(4, 5), lat_cadena("i32"), lat_numero(0));
    CHECK(a_std_string(ti32) == "<tensor i32 [4, 5]>", "resumen i32");
    LatValor ti64 = lat_tensor_ceros(forma2(0, 7), lat_cadena("i64"));
    CHECK(a_std_string(ti64) == "<tensor i64 [0, 7]>", "resumen i64");
    CHECK(lat_es_verdadero(ti64) == 0,
          "un tensor con una dimension 0 es falso");

    // Escalar (grado 0): no tiene forma impresa, un unico elemento.
    LatValor esc = lat_tensor_ceros(lat_lista_de(0), lat_cadena("f32"));
    CHECK(a_std_string(esc) == "<tensor f32 []>", "resumen del tensor escalar");
    CHECK(lat_longitud(esc).como.numero == 1.0,
          "tensor escalar tiene un elemento");
    CHECK(lat_es_verdadero(esc) == 1, "tensor escalar es verdadero");

    limpiar();
}

// ---------------------------------------------------------------------------
// Registro en el GC, alineacion, vistas y marca recursiva
// ---------------------------------------------------------------------------
static void prueba_gc_vistas_y_alineacion() {
    limpiar();
    LatValor datos = lat_lista_de(
        2,
        lat_lista_de(3, lat_numero(1), lat_numero(2), lat_numero(3)),
        lat_lista_de(3, lat_numero(4), lat_numero(5), lat_numero(6)));
    LatValor tipo = lat_cadena("f64");
    size_t base = lat_registro_cantidad();

    LatValor t = lat_tensor_desde_lista(datos, tipo);
    CHECK(lat_registro_cantidad() == base + 1,
          "un tensor de 6 elementos registra una sola entrada");
    LatTensor* pt = t.como.tensor;
    CHECK(pt && pt->refs == 1, "refs inicial es 1");
    CHECK(pt->propietario == pt->datos && pt->base == nullptr &&
              pt->bytes == 6 * sizeof(double),
          "el tensor dueno guarda propietario, bytes y no tiene base");
    uintptr_t dir = reinterpret_cast<uintptr_t>(pt->datos);
    CHECK(dir != 0 && (dir % 64) == 0,
          "el buffer de datos esta alineado a 64 bytes");
    CHECK(pt->grado == 2 && pt->forma[0] == 2 && pt->forma[1] == 3 &&
              pt->pasos[0] == 3 && pt->pasos[1] == 1 &&
              pt->desplazamiento == 0,
          "forma, pasos y desplazamiento iniciales");

    LatValor v = lat_tensor_transponer(t);
    CHECK(lat_registro_cantidad() == base + 2,
          "la vista registra su propia entrada");
    LatTensor* pv = v.como.tensor;
    CHECK(pv && pv->propietario == nullptr && pv->base == pt && pv->bytes == 0 &&
              pv->datos == pt->datos && pv->desplazamiento == 0,
          "la vista comparte datos, no es propietaria y apunta a su base");
    CHECK(pv->forma[0] == 3 && pv->forma[1] == 2 &&
              pv->pasos[0] == 1 && pv->pasos[1] == 3,
          "transponer invierte forma y pasos");

    LatValor vv = lat_tensor_rebanar(v, lat_numero(0), lat_numero(1), lat_numero(3));
    CHECK(lat_registro_cantidad() == base + 3,
          "vista de vista registra otra entrada");
    LatTensor* pvv = vv.como.tensor;
    CHECK(pvv && pvv->base == pt && pvv->propietario == nullptr,
          "vista de vista apunta directamente al dueno");
    CHECK(pvv->desplazamiento == 1 && pvv->forma[0] == 2 && pvv->forma[1] == 2,
          "desplazamiento acumulado en la vista de vista");

    // marcar_valor debe conservar al dueno mientras la vista sea alcanzable.
    LatValor* raizVista[1] = { &vv };
    lat_raices_empujar(raizVista, 1);
    lat_recoger(lat_nulo());
    lat_raices_sacar();
    // El barrido conserva la vista enraizada y al dueno que marca vía `base`;
    // la vista intermedia (v) no es alcanzable y se libera.
    CHECK(lat_registro_cantidad() == 2,
          "la cadena de vistas mantiene vivo al dueno tras el barrido");
    CHECK(lat_tensor_leer(vv, lat_lista_de(2, lat_numero(0), lat_numero(0)))
                  .como.numero == 2.0 &&
              lat_tensor_leer(vv, lat_lista_de(2, lat_numero(1), lat_numero(1)))
                  .como.numero == 6.0,
          "los datos de la vista siguen siendo validos tras el barrido");
    lat_tensor_escribir(vv, lat_lista_de(2, lat_numero(1), lat_numero(1)),
                        lat_numero(99));
    CHECK(lat_tensor_leer(t, lat_lista_de(2, lat_numero(1), lat_numero(2)))
                  .como.numero == 99.0,
          "escribir en la vista modifica al dueno");

    // Sin raices, el barrido libera los tres tensores.
    LatValor nulo = lat_nulo();
    LatValor* raizNula[1] = { &nulo };
    lat_raices_empujar(raizNula, 1);
    lat_recoger(lat_nulo());
    lat_raices_sacar();
    CHECK(lat_registro_cantidad() == 0,
          "sin raices el barrido libera vista, vista de vista y dueno");
    limpiar();
}

// ---------------------------------------------------------------------------
// Retener / liberar por conteo de referencias (sin mezclar con el barrido)
// ---------------------------------------------------------------------------
static void prueba_retener_liberar() {
    limpiar();
    LatValor forma = forma2(2, 2);
    LatValor tipo = lat_cadena("f32");
    size_t base = lat_registro_cantidad();
    LatValor t = lat_tensor_ceros(forma, tipo);
    CHECK(lat_registro_cantidad() == base + 1,
          "el tensor registra una entrada al crearse");
    LatTensor* pt = t.como.tensor;
    lat_valor_retener(t);
    CHECK(pt->refs == 2, "lat_valor_retener incrementa refs");
    lat_valor_liberar(t);
    CHECK(pt->refs == 1, "lat_valor_liberar decrementa refs");
    CHECK(lat_registro_cantidad() == base + 1,
          "el tensor sigue registrado mientras refs > 0");
    // La ultima liberacion da de baja el bloque y libera el buffer.
    lat_valor_liberar(t);
    CHECK(lat_registro_cantidad() == base,
          "la ultima liberacion quita el tensor del registro");
    limpiar();
}

// ---------------------------------------------------------------------------
// Errores validados en la frontera: no dejan bloques registrados
// ---------------------------------------------------------------------------
static void prueba_errores_y_limpieza() {
    limpiar();
    LatValor f23 = forma2(2, 3);
    LatValor f32 = lat_cadena("f32");
    LatValor f16 = lat_cadena("f16");
    LatValor num2 = lat_numero(2);
    LatValor neg = lat_lista_de(2, lat_numero(-1), lat_numero(2));
    LatValor frac = lat_lista_de(1, lat_numero(1.5));
    LatValor enorme = forma2(10000000000.0, 10000000000.0);
    probar_error([&] {
        (void)lat_tensor_crear(f23, f16);
    }, "tensor.crear", "tipo de tensor desconocido");
    probar_error([&] {
        (void)lat_tensor_crear(num2, f32);
    }, "tensor.crear", "forma no es lista");
    probar_error([&] {
        (void)lat_tensor_crear(neg, f32);
    }, "negativ", "dimension negativa");
    probar_error([&] {
        (void)lat_tensor_crear(frac, f32);
    }, "entero", "dimension fraccionaria");
    probar_error([&] {
        (void)lat_tensor_crear(enorme, f32);
    }, "desborda", "producto de dimensiones desborda size_t");

    size_t antes = lat_registro_cantidad();
    LatValor ok = lat_tensor_crear(f23, lat_cadena("f64"));
    CHECK(lat_registro_cantidad() == antes + 2,
          "crear registra el tipo (cadena) y un unico tensor");
    LatValor malo = lat_nulo();
    size_t antesError = lat_registro_cantidad();
    probar_error([&] {
        (void)lat_tensor_forma(malo);
    }, "tensor.forma", "forma con valor que no es tensor");
    // lat_lanzar_error registra una cadena para el mensaje capturable; lo que
    // se comprueba es que el error no deja ningun LatTensor registrado.
    CHECK(lat_registro_cantidad() <= antesError + 1,
          "un error de tensor no registra tensores nuevos");
    (void)ok;
    limpiar();
}

int main() {
    prueba_tipo_y_cadena();
    prueba_gc_vistas_y_alineacion();
    prueba_retener_liberar();
    prueba_errores_y_limpieza();
    std::cout << "\nResultado: " << g_checks << " comprobaciones, "
              << g_fallos << " fallos.\n";
    return g_fallos == 0 ? 0 : 1;
}
