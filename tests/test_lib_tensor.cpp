// test_lib_tensor.cpp — PLAN_IA.md (IA3).
//
// Pruebas directas de la librería nativa `tensor` y de la parte de RNG de
// `ia`: creación (ceros/unos/llena/aleatorio/desde_lista/a_lista), metadatos,
// vistas (rebanar/remodelar/transponer/aplanar) con propiedad compartida,
// lectura/escritura por coordenadas, operaciones elemento a elemento con
// broadcasting v1, matmul f32/f64 (incluido el camino no contiguo), reducciones,
// dtypes i32/i64, determinismo del RNG, permutaciones, configuración de hilos
// y errores capturables en la frontera. No mide fugas (eso lo hace
// tools/valgrind.sh); las pruebas de GC viven en test_runtime_tensor.cpp.

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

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

static bool cerca(double a, double b, double tol = 1e-6) {
    return std::fabs(a - b) <= tol;
}

static LatValor forma2(double a, double b) {
    return lat_lista_de(2, lat_numero(a), lat_numero(b));
}

static LatValor forma3(double a, double b, double c) {
    return lat_lista_de(3, lat_numero(a), lat_numero(b), lat_numero(c));
}

static LatValor idx1(double a) {
    return lat_lista_de(1, lat_numero(a));
}

static LatValor idx2(double a, double b) {
    return lat_lista_de(2, lat_numero(a), lat_numero(b));
}

static LatValor idx3(double a, double b, double c) {
    return lat_lista_de(3, lat_numero(a), lat_numero(b), lat_numero(c));
}

static LatValor lista2(double a, double b) {
    return lat_lista_de(2, lat_numero(a), lat_numero(b));
}

static LatValor lista3(double a, double b, double c) {
    return lat_lista_de(3, lat_numero(a), lat_numero(b), lat_numero(c));
}

static LatValor matriz2x3(double base) {
    return lat_lista_de(
        2,
        lat_lista_de(3, lat_numero(base + 1), lat_numero(base + 2), lat_numero(base + 3)),
        lat_lista_de(3, lat_numero(base + 4), lat_numero(base + 5), lat_numero(base + 6)));
}

static LatValor matriz2x2(double a, double b, double c, double d) {
    return lat_lista_de(2, lat_lista_de(2, lat_numero(a), lat_numero(b)),
                        lat_lista_de(2, lat_numero(c), lat_numero(d)));
}

static double lee1(LatValor t, double a) {
    LatValor r = lat_tensor_leer(t, idx1(a));
    return r.tipo == LAT_NUMERO ? r.como.numero : std::nan("");
}

static double lee2(LatValor t, double a, double b) {
    LatValor r = lat_tensor_leer(t, idx2(a, b));
    return r.tipo == LAT_NUMERO ? r.como.numero : std::nan("");
}

static double lee3(LatValor t, double a, double b, double c) {
    LatValor r = lat_tensor_leer(t, idx3(a, b, c));
    return r.tipo == LAT_NUMERO ? r.como.numero : std::nan("");
}

// ---------------------------------------------------------------------------
// Creacion, metadatos, desde_lista/a_lista y aleatorio determinista
// ---------------------------------------------------------------------------
static void prueba_creacion_y_metadatos() {
    limpiar();

    LatValor c = lat_tensor_ceros(forma2(2, 3), lat_cadena("f32"));
    CHECK(c.tipo == LAT_TENSOR, "ceros devuelve un tensor");
    CHECK(a_std_string(lat_tensor_tipo(c)) == "f32", "tipo f32");
    CHECK(lat_tensor_grado(c).como.numero == 2.0, "grado 2");
    CHECK(a_std_string(lat_tensor_forma(c)) == "[2, 3]", "forma [2, 3]");
    CHECK(lat_tensor_tamanio(c).como.numero == 6.0, "tamanio 6");
    CHECK(lat_tensor_es_contiguo(c).tipo == LAT_LOGICO &&
              lat_tensor_es_contiguo(c).como.logico == 1,
          "ceros es contiguo");
    CHECK(lee2(c, 0, 0) == 0.0 && lee2(c, 1, 2) == 0.0,
          "ceros inicializa todos los elementos a 0");

    LatValor u = lat_tensor_unos(forma3(2, 1, 3), lat_cadena("f64"));
    CHECK(lat_tensor_grado(u).como.numero == 3.0, "unos con grado 3");
    CHECK(a_std_string(lat_tensor_tipo(u)) == "f64", "tipo f64");
    CHECK(lee3(u, 1, 0, 2) == 1.0 && lee3(u, 0, 0, 0) == 1.0,
          "unos inicializa todos los elementos a 1");
    LatValor u32 = lat_tensor_unos(forma2(2, 2), lat_cadena("f32"));
    LatValor ui32 = lat_tensor_unos(forma2(2, 2), lat_cadena("i32"));
    LatValor ui64 = lat_tensor_unos(forma2(2, 2), lat_cadena("i64"));
    CHECK(lee2(u32, 1, 0) == 1.0 && lee2(ui32, 1, 0) == 1.0 &&
              lee2(ui64, 1, 0) == 1.0,
          "unos escribe entero 1 en f32/i32/i64 (no rellena bytes)");

    LatValor l = lat_tensor_llena(forma2(2, 2), lat_cadena("i32"), lat_numero(-7));
    CHECK(lat_tensor_tipo(l).tipo == LAT_CADENA &&
              std::string(lat_tensor_tipo(l).como.cadena) == "i32",
          "tipo i32");
    CHECK(lee2(l, 1, 1) == -7.0, "llena con valor negativo");

    LatValor f64 = lat_tensor_llena(forma2(2, 2), lat_cadena("f64"), lat_numero(2.5));
    CHECK(cerca(lee2(f64, 0, 1), 2.5), "llena f64 con decimal");

    // desde_lista / a_lista
    LatValor d = lat_tensor_desde_lista(matriz2x3(0), lat_cadena("f64"));
    CHECK(a_std_string(lat_tensor_forma(d)) == "[2, 3]",
          "desde_lista infiere la forma");
    CHECK(lee2(d, 1, 2) == 6.0, "desde_lista llena en orden row-major");
    CHECK(a_std_string(lat_tensor_a_lista(d)) == "[[1, 2, 3], [4, 5, 6]]",
          "a_lista reconstruye listas anidadas");
    LatValor i32 = lat_tensor_desde_lista(matriz2x2(1, 2, 3, 4), lat_cadena("i32"));
    CHECK(a_std_string(lat_tensor_a_lista(i32)) == "[[1, 2], [3, 4]]",
          "a_lista funciona con i32");
    LatValor vacio = lat_tensor_desde_lista(lat_lista_de(0), lat_cadena("f32"));
    CHECK(lat_tensor_grado(vacio).como.numero == 1.0 &&
              lat_tensor_tamanio(vacio).como.numero == 0.0 &&
              a_std_string(lat_tensor_forma(vacio)) == "[0]" &&
              a_std_string(lat_tensor_a_lista(vacio)) == "[]",
          "desde_lista vacia produce forma [0]");

    // aleatorio con semilla externa: determinista y en [0, 1)
    LatValor s1 = lat_ia_semilla(lat_numero(42));
    CHECK(s1.tipo == LAT_NULO, "ia.semilla devuelve nulo");
    LatValor a1 = lat_tensor_aleatorio(forma2(4, 4), lat_cadena("f32"));
    LatValor b1 = lat_tensor_aleatorio(forma2(4, 4), lat_cadena("f32"));
    lat_ia_semilla(lat_numero(42));
    LatValor a2 = lat_tensor_aleatorio(forma2(4, 4), lat_cadena("f32"));
    LatValor b2 = lat_tensor_aleatorio(forma2(4, 4), lat_cadena("f32"));
    bool iguales = true;
    bool rango = true;
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            double v1 = lee2(a1, i, j), v2 = lee2(a2, i, j);
            if (v1 != v2) iguales = false;
            if (v1 < 0.0 || v1 >= 1.0) rango = false;
            if (lee2(b1, i, j) != lee2(b2, i, j)) iguales = false;
        }
    }
    CHECK(iguales, "tensor.aleatorio es determinista con la misma semilla");
    CHECK(rango, "tensor.aleatorio f32 genera valores en [0, 1)");

    LatValor seed2 = lat_tensor_aleatorio(forma2(1, 1), lat_cadena("f64"));
    CHECK(seed2.tipo == LAT_TENSOR && lee2(seed2, 0, 0) >= 0.0 &&
              lee2(seed2, 0, 0) < 1.0,
          "tensor.aleatorio f64 en rango");

    // Errores de creacion
    probar_error([] {
        (void)lat_tensor_crear(forma2(2, 2), lat_cadena("f16"));
    }, "tensor.crear", "tipo desconocido");
    probar_error([] {
        (void)lat_tensor_llena(forma2(2, 2), lat_cadena("i32"), lat_numero(1.5));
    }, "entero", "llena i32 con fraccionario");
    probar_error([] {
        (void)lat_tensor_llena(forma2(2, 2), lat_cadena("f32"), lat_cadena("x"));
    }, "se esperaba un n", "llena con valor no numerico");
    probar_error([] {
        (void)lat_tensor_crear(lat_cadena("2"),
                               lat_cadena("f32"));
    }, "forma", "crear con forma no-lista");
    limpiar();
}

// ---------------------------------------------------------------------------
// Vistas: rebanar, remodelar, transponer, aplanar, copiar
// ---------------------------------------------------------------------------
static void prueba_vistas() {
    limpiar();
    LatValor base = lat_tensor_desde_lista(matriz2x3(0), lat_cadena("f64"));

    LatValor fila = lat_tensor_rebanar(base, lat_numero(0), lat_numero(1), lat_numero(2));
    CHECK(a_std_string(lat_tensor_forma(fila)) == "[1, 3]",
          "rebanar fila 1..2 conserva forma [1, 3]");
    CHECK(lat_tensor_es_contiguo(fila).como.logico == 1,
          "una rebanada de filas completas es contigua");
    CHECK(lee2(fila, 0, 0) == 4.0 && lee2(fila, 0, 2) == 6.0,
          "rebanar fila devuelve la fila correcta");
    lat_tensor_escribir(fila, idx2(0, 1), lat_numero(55));
    CHECK(lee2(base, 1, 1) == 55.0, "escribir en la vista modifica al dueno");

    LatValor col = lat_tensor_rebanar(base, lat_numero(1), lat_numero(1), lat_numero(3));
    CHECK(a_std_string(lat_tensor_forma(col)) == "[2, 2]",
          "rebanar columnas da forma [2, 2]");
    CHECK(lat_tensor_es_contiguo(col).como.logico == 0,
          "una rebanada de columnas no es contigua");
    CHECK(lee2(col, 0, 0) == 2.0 && lee2(col, 1, 1) == 6.0,
          "rebanar columnas lee los valores correctos");
    LatValor colCopia = lat_tensor_copiar(col);
    CHECK(lat_tensor_es_contiguo(colCopia).como.logico == 1,
          "copiar devuelve un tensor contiguo");
    CHECK(a_std_string(lat_tensor_a_lista(colCopia)) == "[[2, 3], [55, 6]]",
          "copiar conserva los datos de la vista");
    lat_tensor_escribir(colCopia, idx2(0, 0), lat_numero(-1));
    CHECK(lee2(base, 0, 1) == 2.0, "copiar es independiente del dueno");

    LatValor tr = lat_tensor_transponer(base);
    CHECK(a_std_string(lat_tensor_forma(tr)) == "[3, 2]",
          "transponer invierte la forma");
    CHECK(lat_tensor_es_contiguo(tr).como.logico == 0,
          "la transpuesta no es contigua");
    CHECK(a_std_string(lat_tensor_a_lista(tr)) == "[[1, 4], [2, 55], [3, 6]]",
          "transponer reconstruye la matriz transpuesta");
    LatValor trCopia = lat_tensor_copiar(tr);
    CHECK(lat_tensor_es_contiguo(trCopia).como.logico == 1 &&
              a_std_string(lat_tensor_a_lista(trCopia)) == "[[1, 4], [2, 55], [3, 6]]",
          "copiar la transpuesta la hace contigua");

    LatValor rem = lat_tensor_remodelar(base, forma2(3, 2));
    CHECK(a_std_string(lat_tensor_forma(rem)) == "[3, 2]",
          "remodelar cambia la forma");
    CHECK(lee2(rem, 1, 0) == 3.0 && lee2(rem, 2, 1) == 6.0,
          "remodelar reinterpreta los datos");
    lat_tensor_escribir(rem, idx2(0, 0), lat_numero(10));
    CHECK(lee2(base, 0, 0) == 10.0, "remodelar es una vista compartida");

    LatValor plano = lat_tensor_aplanar(base);
    CHECK(a_std_string(lat_tensor_forma(plano)) == "[6]" &&
              a_std_string(lat_tensor_a_lista(plano)) == "[10, 2, 3, 4, 55, 6]",
          "aplanar produce un vector con el orden logico");

    // Vistas de vistas y encadenamiento de base
    LatValor sub = lat_tensor_rebanar(plano, lat_numero(0), lat_numero(1), lat_numero(4));
    CHECK(a_std_string(lat_tensor_forma(sub)) == "[3]" &&
              a_std_string(lat_tensor_a_lista(sub)) == "[2, 3, 4]",
          "rebanar vista aplanada");
    CHECK(sub.como.tensor->base == base.como.tensor,
          "la vista de vista apunta directamente al dueno");

    // Errores de vistas
    probar_error([&] {
        (void)lat_tensor_rebanar(base, lat_numero(2), lat_numero(0), lat_numero(1));
    }, "fuera de rango", "rebanar eje inexistente");
    probar_error([&] {
        (void)lat_tensor_rebanar(base, lat_numero(0), lat_numero(2), lat_numero(1));
    }, "rango [", "rebanar inicio > fin");
    probar_error([&] {
        (void)lat_tensor_rebanar(base, lat_numero(0), lat_numero(-1), lat_numero(2));
    }, "negativos", "rebanar con indice negativo");
    probar_error([&] {
        (void)lat_tensor_remodelar(col, lat_lista_de(1, lat_numero(4)));
    }, "contiguo", "remodelar una vista no contigua");
    probar_error([&] {
        (void)lat_tensor_remodelar(base, lat_lista_de(1, lat_numero(5)));
    }, "remodelar", "remodelar a otra cantidad de elementos");
    probar_error([&] {
        (void)lat_tensor_aplanar(tr);
    }, "contiguo", "aplanar una vista no contigua");
    limpiar();
}

// ---------------------------------------------------------------------------
// Operaciones elemento a elemento y broadcasting v1
// ---------------------------------------------------------------------------
static void prueba_operaciones() {
    limpiar();
    LatValor a = lat_tensor_desde_lista(matriz2x3(0), lat_cadena("f64"));
    LatValor diez = lat_tensor_llena(forma2(2, 3), lat_cadena("f64"), lat_numero(10));

    LatValor suma = lat_tensor_sumar(a, diez);
    CHECK(a_std_string(lat_tensor_forma(suma)) == "[2, 3]" &&
              lee2(suma, 0, 0) == 11.0 && lee2(suma, 1, 2) == 16.0,
          "sumar elemento a elemento con misma forma");
    LatValor resta = lat_tensor_restar(diez, a);
    CHECK(lee2(resta, 0, 0) == 9.0 && lee2(resta, 1, 2) == 4.0,
          "restar no es conmutativa");
    LatValor prod = lat_tensor_multiplicar(a, lat_tensor_llena(forma2(2, 3), lat_cadena("f64"), lat_numero(2)));
    CHECK(lee2(prod, 0, 2) == 6.0 && lee2(prod, 1, 0) == 8.0,
          "multiplicar elemento a elemento");

    // Escalares por ambos lados
    LatValor s1 = lat_tensor_sumar(a, lat_numero(2));
    LatValor s2 = lat_tensor_sumar(lat_numero(2), a);
    CHECK(lee2(s1, 0, 0) == 3.0 && lee2(s1, 1, 2) == 8.0 &&
              lee2(s2, 0, 0) == 3.0,
          "sumar con escalar");
    LatValor escRest = lat_tensor_restar(lat_numero(10), a);
    CHECK(lee2(escRest, 0, 0) == 9.0 && lee2(escRest, 1, 2) == 4.0,
          "restar escalar - tensor");
    LatValor escProd = lat_tensor_multiplicar_escalar(a, lat_numero(-2));
    CHECK(lee2(escProd, 0, 0) == -2.0 && lee2(escProd, 1, 2) == -12.0,
          "multiplicar_escalar");
    LatValor neg = lat_tensor_negativo(a);
    CHECK(lee2(neg, 1, 1) == -5.0, "negativo");

    // relu
    LatValor rbase = lat_tensor_restar(a, lat_numero(4));
    LatValor r = lat_tensor_relu(rbase);
    CHECK(lee2(r, 0, 0) == 0.0 && lee2(r, 0, 2) == 0.0 &&
              lee2(r, 1, 1) == 1.0 && lee2(r, 1, 2) == 2.0,
          "relu devuelve 0 para negativos y conserva positivos");

    // Broadcasting v1: vector de la ultima dimension (sesgo/fila)
    LatValor bias = lat_tensor_desde_lista(lista3(10, 20, 30), lat_cadena("f64"));
    LatValor bs = lat_tensor_sumar(a, bias);
    CHECK(lee2(bs, 0, 0) == 11.0 && lee2(bs, 1, 1) == 25.0 &&
              lee2(bs, 1, 2) == 36.0,
          "broadcasting [2, 3] + [3]");
    LatValor bsInv = lat_tensor_sumar(bias, a);
    CHECK(lee2(bsInv, 1, 0) == 14.0, "broadcasting [3] + [2, 3]");
    LatValor br = lat_tensor_restar(a, bias);
    CHECK(lee2(br, 0, 0) == -9.0 && lee2(br, 1, 2) == -24.0,
          "broadcasting en restar");
    LatValor bm = lat_tensor_multiplicar(a, bias);
    CHECK(lee2(bm, 0, 2) == 90.0 && lee2(bm, 1, 1) == 100.0,
          "broadcasting en multiplicar");

    LatValor t3 = lat_tensor_llena(forma3(2, 2, 3), lat_cadena("f64"), lat_numero(1));
    LatValor bias3 = lat_tensor_desde_lista(lista3(1, 2, 3), lat_cadena("f64"));
    LatValor t3s = lat_tensor_sumar(t3, bias3);
    CHECK(a_std_string(lat_tensor_forma(t3s)) == "[2, 2, 3]" &&
              lee3(t3s, 1, 1, 2) == 4.0 && lee3(t3s, 0, 0, 0) == 2.0,
          "broadcasting sobre la ultima dimension en 3-D");
    CHECK(lat_tensor_suma_total(t3s).como.numero == 36.0,
          "suma de tensor 3-D con broadcasting");

    // Errores de broadcasting y tipo
    probar_error([&] {
        (void)lat_tensor_sumar(a, lat_tensor_llena(forma2(2, 2), lat_cadena("f64"), lat_numero(1)));
    }, "broadcasting", "formas incompatibles [2, 3] y [2, 2]");
    probar_error([&] {
        (void)lat_tensor_sumar(a, lat_tensor_llena(lat_lista_de(1, lat_numero(4)),
                                                    lat_cadena("f64"), lat_numero(1)));
    }, "broadcasting", "vector de ultima dimension incompatible");
    probar_error([&] {
        (void)lat_tensor_sumar(a, lat_tensor_llena(forma2(2, 3), lat_cadena("f32"), lat_numero(1)));
    }, "tipos incompatibles", "sumar f64 y f32");
    probar_error([&] {
        (void)lat_tensor_sumar(lat_tensor_llena(forma2(2, 2), lat_cadena("i32"), lat_numero(1)),
                               lat_tensor_llena(forma2(2, 2), lat_cadena("i32"), lat_numero(1)));
    }, "f32/f64", "sumar i32 no soportado");
    probar_error([&] {
        (void)lat_tensor_relu(lat_tensor_llena(forma2(2, 2), lat_cadena("i32"), lat_numero(1)));
    }, "f32/f64", "relu sobre i32");
    probar_error([&] {
        (void)lat_tensor_multiplicar_escalar(a, lat_cadena("2"));
    }, "escalar", "multiplicar_escalar con escalar no numerico");
    limpiar();
}

// ---------------------------------------------------------------------------
// matmul (f64/f32, valores conocidos, vistas no contiguas, errores)
// ---------------------------------------------------------------------------
static void prueba_matmul() {
    limpiar();
    LatValor A = lat_tensor_desde_lista(matriz2x3(0), lat_cadena("f64"));
    LatValor B = lat_tensor_desde_lista(
        lat_lista_de(3,
            lat_lista_de(2, lat_numero(7), lat_numero(8)),
            lat_lista_de(2, lat_numero(9), lat_numero(10)),
            lat_lista_de(2, lat_numero(11), lat_numero(12))),
        lat_cadena("f64"));
    LatValor C = lat_tensor_matmul(A, B);
    CHECK(a_std_string(lat_tensor_forma(C)) == "[2, 2]", "matmul da forma [2, 2]");
    CHECK(lee2(C, 0, 0) == 58.0 && lee2(C, 0, 1) == 64.0 &&
              lee2(C, 1, 0) == 139.0 && lee2(C, 1, 1) == 154.0,
          "matmul f64 con valores conocidos");
    CHECK(lat_tensor_suma_total(C).como.numero == 415.0 &&
              lat_tensor_media(C).como.numero == 103.75 &&
              lat_tensor_maximo(C).como.numero == 154.0 &&
              lat_tensor_minimo(C).como.numero == 58.0,
          "reducciones sobre el resultado de matmul");

    // f32
    LatValor A32 = lat_tensor_desde_lista(matriz2x3(0), lat_cadena("f32"));
    LatValor B32 = lat_tensor_desde_lista(
        lat_lista_de(3,
            lat_lista_de(2, lat_numero(7), lat_numero(8)),
            lat_lista_de(2, lat_numero(9), lat_numero(10)),
            lat_lista_de(2, lat_numero(11), lat_numero(12))),
        lat_cadena("f32"));
    LatValor C32 = lat_tensor_matmul(A32, B32);
    CHECK(a_std_string(lat_tensor_tipo(C32)) == "f32" &&
              cerca(lee2(C32, 0, 0), 58.0) && cerca(lee2(C32, 1, 1), 154.0),
          "matmul f32 con valores conocidos");

    // Operando no contiguo: A^T * A (camino lento)
    LatValor At = lat_tensor_transponer(A);
    LatValor ATA = lat_tensor_matmul(At, A);
    CHECK(a_std_string(lat_tensor_forma(ATA)) == "[3, 3]",
          "matmul con transpuesta da forma [3, 3]");
    CHECK(cerca(lee2(ATA, 0, 0), 17.0) && cerca(lee2(ATA, 0, 2), 27.0) &&
              cerca(lee2(ATA, 1, 1), 29.0) && cerca(lee2(ATA, 2, 2), 45.0),
          "matmul con operando transpuesto (no contiguo)");

    // Matriz identidad via llena? Construir 3x3 identidad con escribir
    LatValor I = lat_tensor_ceros(forma2(3, 3), lat_cadena("f64"));
    lat_tensor_escribir(I, idx2(0, 0), lat_numero(1));
    lat_tensor_escribir(I, idx2(1, 1), lat_numero(1));
    lat_tensor_escribir(I, idx2(2, 2), lat_numero(1));
    LatValor AI = lat_tensor_matmul(A, I);
    CHECK(lee2(AI, 0, 0) == 1.0 && lee2(AI, 1, 2) == 6.0,
          "matmul por identidad 3x3");

    // Errores
    probar_error([&] {
        (void)lat_tensor_matmul(A, A);
    }, "dimensiones incompatibles", "matmul [2, 3] * [2, 3]");
    probar_error([&] {
        (void)lat_tensor_matmul(lat_tensor_ceros(lat_lista_de(1, lat_numero(3)),
                                                 lat_cadena("f64")),
                                lat_tensor_ceros(lat_lista_de(1, lat_numero(3)),
                                                 lat_cadena("f64")));
    }, "2-D", "matmul con tensores 1-D");
    probar_error([&] {
        (void)lat_tensor_matmul(A, lat_tensor_ceros(forma2(3, 2), lat_cadena("f32")));
    }, "tipos incompatibles", "matmul f64 * f32");
    probar_error([&] {
        (void)lat_tensor_matmul(lat_tensor_ceros(forma2(2, 2), lat_cadena("i32")),
                                lat_tensor_ceros(forma2(2, 2), lat_cadena("i32")));
    }, "matmul solo admite f32/f64", "matmul i32");
    probar_error([&] {
        (void)lat_tensor_matmul(lat_cadena("x"), B);
    }, "tensor.matmul", "matmul con no-tensor");
    limpiar();
}

// ---------------------------------------------------------------------------
// Reducciones y casos limite
// ---------------------------------------------------------------------------
static void prueba_reducciones() {
    limpiar();
    LatValor t = lat_tensor_desde_lista(
        lat_lista_de(3, lat_numero(1.5), lat_numero(-2.5), lat_numero(4.0)),
        lat_cadena("f64"));
    CHECK(cerca(lat_tensor_suma_total(t).como.numero, 3.0), "suma_total");
    CHECK(cerca(lat_tensor_media(t).como.numero, 1.0), "media");
    CHECK(lat_tensor_maximo(t).como.numero == 4.0, "maximo");
    CHECK(lat_tensor_minimo(t).como.numero == -2.5, "minimo");

    LatValor tr = lat_tensor_transponer(
        lat_tensor_desde_lista(matriz2x3(0), lat_cadena("f64")));
    CHECK(cerca(lat_tensor_suma_total(tr).como.numero, 21.0),
          "reduccion sobre vista no contigua");
    CHECK(cerca(lat_tensor_maximo(tr).como.numero, 6.0) &&
              cerca(lat_tensor_minimo(tr).como.numero, 1.0),
          "maximo/minimo sobre vista no contigua");

    LatValor vacio = lat_tensor_ceros(lat_lista_de(1, lat_numero(0)), lat_cadena("f32"));
    CHECK(lat_tensor_suma_total(vacio).como.numero == 0.0,
          "suma_total de tensor vacio es 0");
    probar_error([&] { (void)lat_tensor_media(vacio); }, "reducir",
                 "media de tensor vacio");
    probar_error([&] { (void)lat_tensor_maximo(vacio); }, "reducir",
                 "maximo de tensor vacio");
    probar_error([&] { (void)lat_tensor_minimo(vacio); }, "reducir",
                 "minimo de tensor vacio");
    probar_error([] {
        (void)lat_tensor_suma_total(lat_tensor_llena(forma2(2, 2), lat_cadena("i32"),
                                                     lat_numero(1)));
    }, "f32/f64", "reduccion sobre i32");
    limpiar();
}

// ---------------------------------------------------------------------------
// Dtypes i32/i64 y validacion de valores/indices/errores
// ---------------------------------------------------------------------------
static void prueba_i32_i64_y_errores() {
    limpiar();
    LatValor t = lat_tensor_desde_lista(matriz2x2(1, -2, 3, 4), lat_cadena("i32"));
    CHECK(lee2(t, 0, 1) == -2.0 && a_std_string(lat_tensor_a_lista(t)) == "[[1, -2], [3, 4]]",
          "tensor i32 conserva valores negativos");
    lat_tensor_escribir(t, idx2(0, 0), lat_numero(-2147483648.0));
    CHECK(lee2(t, 0, 0) == -2147483648.0, "i32 admite INT32_MIN");
    lat_tensor_escribir(t, idx2(1, 1), lat_numero(2147483647));
    CHECK(lee2(t, 1, 1) == 2147483647.0, "i32 admite INT32_MAX");

    LatValor i64 = lat_tensor_llena(lat_lista_de(1, lat_numero(3)), lat_cadena("i64"),
                                    lat_numero(-9007199254740991.0));
    CHECK(lat_tensor_tipo(i64).tipo == LAT_CADENA &&
              std::string(lat_tensor_tipo(i64).como.cadena) == "i64" &&
              lee1(i64, 2) == -9007199254740991.0,
          "i64 conserva enteros exactos");

    // Errores de valor
    probar_error([&] {
        lat_tensor_escribir(t, idx2(0, 0), lat_numero(1.5));
    }, "entero", "escribir fraccionario en i32");
    probar_error([&] {
        lat_tensor_escribir(t, idx2(0, 0), lat_numero(2147483648.0));
    }, "cabe en i32", "escribir fuera de rango en i32");
    probar_error([&] {
        lat_tensor_escribir(i64, idx1(0), lat_numero(9223372036854775808.0));
    }, "cabe en i64", "escribir 2^63 en i64");
    LatValor f32 = lat_tensor_ceros(forma2(1, 1), lat_cadena("f32"));
    probar_error([&] {
        lat_tensor_escribir(f32, idx2(0, 0), lat_numero(1e300));
    }, "cabe en f32", "escribir valor mayor que FLT_MAX en f32");
    probar_error([&] {
        lat_tensor_escribir(f32, idx2(0, 0), lat_numero(std::nan("")));
    }, "finito", "escribir NaN");
    probar_error([&] {
        lat_tensor_escribir(f32, idx2(0, 0), lat_cadena("1"));
    }, "se esperaba un n", "escribir cadena");

    // Errores de indices
    probar_error([&] {
        (void)lat_tensor_leer(t, idx2(2, 0));
    }, "fuera de rango", "indice fuera de rango");
    probar_error([&] {
        (void)lat_tensor_leer(t, idx1(0));
    }, "se esperaban", "cantidad de indices incorrecta");
    probar_error([&] {
        (void)lat_tensor_leer(t, idx2(-1, 0));
    }, "negativos", "indice negativo");
    probar_error([&] {
        (void)lat_tensor_leer(t, idx2(0.5, 0));
    }, "entero", "indice fraccionario");
    probar_error([&] {
        (void)lat_tensor_leer(t, lat_cadena("0,1"));
    }, "lista de enteros", "indices no son lista");

    // Errores de desde_lista
    probar_error([] {
        (void)lat_tensor_desde_lista(
            lat_lista_de(2, lat_lista_de(2, lat_numero(1), lat_numero(2)),
                         lat_lista_de(1, lat_numero(3))),
            lat_cadena("f32"));
    }, "irregulares", "desde_lista irregular");
    probar_error([] {
        (void)lat_tensor_desde_lista(
            lat_lista_de(2, lat_numero(1),
                         lat_lista_de(1, lat_numero(2))),
            lat_cadena("f32"));
    }, "se esperaba un n", "desde_lista con lista donde se espera numero");
    probar_error([] {
        (void)lat_tensor_desde_lista(lat_numero(1), lat_cadena("f32"));
    }, "lista", "desde_lista con no-lista");
    probar_error([] {
        (void)lat_tensor_desde_lista(lat_lista_de(1, lat_numero(1)), lat_cadena("u8"));
    }, "desconocido", "desde_lista con tipo desconocido");

    // Metadatos sobre no-tensor
    probar_error([] { (void)lat_tensor_grado(lat_numero(1)); }, "tensor.grado",
                 "grado de no-tensor");
    probar_error([] { (void)lat_tensor_tamanio(lat_numero(1)); }, "tensor.tamanio",
                 "tamanio de no-tensor");
    limpiar();
}

// ---------------------------------------------------------------------------
// ia: RNG determinista, normal, permutacion y configuracion de hilos
// ---------------------------------------------------------------------------
static void prueba_ia_rng() {
    limpiar();

    lat_ia_semilla(lat_numero(12345));
    LatValor a1 = lat_ia_aleatorio();
    LatValor a2 = lat_ia_aleatorio();
    CHECK(a1.tipo == LAT_NUMERO && a1.como.numero >= 0.0 && a1.como.numero < 1.0,
          "ia.aleatorio en [0, 1)");
    CHECK(a2.como.numero >= 0.0 && a2.como.numero < 1.0 &&
              a1.como.numero != a2.como.numero,
          "ia.aleatorio avanza el estado");
    lat_ia_semilla(lat_numero(12345));
    LatValor b1 = lat_ia_aleatorio();
    LatValor b2 = lat_ia_aleatorio();
    CHECK(a1.como.numero == b1.como.numero && a2.como.numero == b2.como.numero,
          "ia.aleatorio es determinista con la misma semilla");
    lat_ia_semilla(lat_numero(999));
    LatValor c1 = lat_ia_aleatorio();
    CHECK(c1.como.numero != a1.como.numero, "otra semilla produce otra secuencia");

    // Normal
    lat_ia_semilla(lat_numero(7));
    LatValor n0 = lat_ia_aleatorio_normal(lat_numero(3.5), lat_numero(0.0));
    CHECK(n0.tipo == LAT_NUMERO && n0.como.numero == 3.5,
          "aleatorio_normal con desv 0 devuelve la media");
    lat_ia_semilla(lat_numero(2024));
    double acum = 0.0;
    bool finitos = true;
    for (int i = 0; i < 500; i++) {
        LatValor x = lat_ia_aleatorio_normal(lat_numero(5.0), lat_numero(2.0));
        if (x.tipo != LAT_NUMERO || !std::isfinite(x.como.numero)) finitos = false;
        else acum += x.como.numero;
    }
    double mediaMuestral = acum / 500.0;
    CHECK(finitos, "aleatorio_normal produce valores finitos");
    CHECK(mediaMuestral > 4.5 && mediaMuestral < 5.5,
          "media muestral de aleatorio_normal cerca de la media");
    probar_error([] {
        (void)lat_ia_aleatorio_normal(lat_cadena("x"), lat_numero(1));
    }, "media", "aleatorio_normal con media no numerica");
    probar_error([] {
        (void)lat_ia_aleatorio_normal(lat_numero(0), lat_numero(-1));
    }, "aleatorio_normal", "aleatorio_normal con desviacion negativa");
    probar_error([] {
        (void)lat_ia_aleatorio_normal(lat_numero(0), lat_cadena("1"));
    }, "aleatorio_normal", "aleatorio_normal con desviacion no numerica");

    // Permutacion
    LatValor p0 = lat_ia_permutacion(lat_numero(0));
    CHECK(p0.tipo == LAT_LISTA && p0.como.lista->longitud == 0,
          "permutacion(0) es lista vacia");
    LatValor p1 = lat_ia_permutacion(lat_numero(1));
    CHECK(p1.tipo == LAT_LISTA && p1.como.lista->longitud == 1 &&
              p1.como.lista->datos[0].como.numero == 0.0,
          "permutacion(1) es [0]");
    lat_ia_semilla(lat_numero(77));
    LatValor perm1 = lat_ia_permutacion(lat_numero(20));
    lat_ia_semilla(lat_numero(77));
    LatValor perm2 = lat_ia_permutacion(lat_numero(20));
    CHECK(perm1.tipo == LAT_LISTA && perm1.como.lista->longitud == 20,
          "permutacion(20) tiene 20 elementos");
    bool esPermutacion = perm1.tipo == LAT_LISTA && perm1.como.lista->longitud == 20;
    bool determinista = perm1.tipo == LAT_LISTA && perm2.tipo == LAT_LISTA &&
                        perm1.como.lista->longitud == perm2.como.lista->longitud;
    std::vector<int> vistos(20, 0);
    if (perm1.tipo == LAT_LISTA && perm1.como.lista->longitud == 20) {
        for (size_t i = 0; i < 20; i++) {
            double d = perm1.como.lista->datos[i].como.numero;
            if (d < 0 || d >= 20 || d != std::trunc(d)) { esPermutacion = false; break; }
            if (vistos[(int)d]++) esPermutacion = false;
            if (perm2.como.lista->datos[i].como.numero != d) determinista = false;
        }
    }
    CHECK(esPermutacion, "permutacion es una permutacion de [0, n)");
    CHECK(determinista, "permutacion es determinista con la misma semilla");
    probar_error([] { (void)lat_ia_permutacion(lat_numero(-1)); }, "negativos",
                 "permutacion con n negativo");
    probar_error([] { (void)lat_ia_permutacion(lat_numero(1.5)); }, "entero",
                 "permutacion con n fraccionario");

    // Configuracion de hilos
    LatValor h = lat_ia_configurar_hilos(lat_numero(4));
    CHECK(h.tipo == LAT_NULO && lat_ia_hilos_configurados() == 4,
          "configurar_hilos fija el valor");
    lat_ia_configurar_hilos(lat_numero(0));
    CHECK(lat_ia_hilos_configurados() == 0, "configurar_hilos(0) restablece");
    probar_error([] { (void)lat_ia_configurar_hilos(lat_numero(-2)); }, "negativos",
                 "configurar_hilos negativo");
    probar_error([] { (void)lat_ia_configurar_hilos(lat_numero(2.5)); }, "entero",
                 "configurar_hilos fraccionario");
    probar_error([] { (void)lat_ia_configurar_hilos(lat_cadena("4")); },
                 "configurar_hilos", "configurar_hilos no numerico");

    limpiar();
}

// ---------------------------------------------------------------------------
// Retropropagacion nativa (IA6)
// ---------------------------------------------------------------------------
static void prueba_retropropagacion() {
    limpiar();

    LatValor A = lat_tensor_desde_lista(
        lat_lista_de(2,
            lat_lista_de(3, lat_numero(1), lat_numero(1), lat_numero(1)),
            lat_lista_de(3, lat_numero(1), lat_numero(1), lat_numero(1))),
        lat_cadena("f64"));
    LatValor B = lat_tensor_desde_lista(
        lat_lista_de(3,
            lat_lista_de(2, lat_numero(7), lat_numero(8)),
            lat_lista_de(2, lat_numero(9), lat_numero(10)),
            lat_lista_de(2, lat_numero(11), lat_numero(12))),
        lat_cadena("f64"));
    LatValor GC = lat_tensor_unos(forma2(2, 2), lat_cadena("f64"));

    LatValor dA = lat_tensor_matmul_retro_a(A, B, GC);
    CHECK(cerca(lee2(dA, 0, 0), 15.0) && cerca(lee2(dA, 1, 2), 23.0),
          "matmul_retro_a calcula dA");
    LatValor dB = lat_tensor_matmul_retro_b(A, B, GC);
    CHECK(cerca(lee2(dB, 0, 0), 2.0) && cerca(lee2(dB, 2, 1), 2.0),
          "matmul_retro_b calcula dB");

    LatValor entradaRelu = lat_tensor_desde_lista(
        lat_lista_de(2, lat_numero(-1), lat_numero(2)), lat_cadena("f64"));
    LatValor gradRelu = lat_tensor_desde_lista(
        lat_lista_de(2, lat_numero(3), lat_numero(4)), lat_cadena("f64"));
    LatValor dRelu = lat_tensor_relu_retro(entradaRelu, gradRelu);
    CHECK(cerca(lat_tensor_leer(dRelu, lat_lista_de(1, lat_numero(0))).como.numero, 0.0) &&
              cerca(lat_tensor_leer(dRelu, lat_lista_de(1, lat_numero(1))).como.numero, 4.0),
          "relu_retro enmascara gradientes negativos");

    LatValor probs = lat_tensor_desde_lista(
        lat_lista_de(2, lat_numero(0.5), lat_numero(0.5)), lat_cadena("f64"));
    LatValor gradSm = lat_tensor_desde_lista(
        lat_lista_de(2, lat_numero(1), lat_numero(2)), lat_cadena("f64"));
    LatValor dSm = lat_tensor_softmax_retro(probs, gradSm);
    CHECK(cerca(lat_tensor_leer(dSm, lat_lista_de(1, lat_numero(0))).como.numero, -0.25) &&
              cerca(lat_tensor_leer(dSm, lat_lista_de(1, lat_numero(1))).como.numero, 0.25),
          "softmax_retro usa suma ponderada por fila");

    LatValor ceGrad = lat_tensor_entropia_cruzada_retro(
        probs,
        lat_tensor_desde_lista(lat_lista_de(2, lat_numero(0), lat_numero(1)),
                               lat_cadena("f64")));
    CHECK(cerca(lat_tensor_leer(ceGrad, lat_lista_de(1, lat_numero(0))).como.numero, 0.5) &&
              cerca(lat_tensor_leer(ceGrad, lat_lista_de(1, lat_numero(1))).como.numero, -0.5),
          "entropia_cruzada_retro calcula gradiente softmax+CE");

    LatValor ceProbGrad = lat_tensor_entropia_cruzada_prob_retro(
        probs,
        lat_tensor_desde_lista(lat_lista_de(1, lat_numero(1)),
                               lat_cadena("i32")));
    CHECK(cerca(lat_tensor_leer(ceProbGrad, lat_lista_de(1, lat_numero(0))).como.numero, 0.0) &&
              cerca(lat_tensor_leer(ceProbGrad, lat_lista_de(1, lat_numero(1))).como.numero, -2.0),
          "entropia_cruzada_prob_retro devuelve derivada respecto de probabilidades");

    LatValor normalizada = lat_tensor_normalizacion_capa(
        lat_tensor_desde_lista(
            lat_lista_de(2, lat_numero(1), lat_numero(3)), lat_cadena("f64")),
        lat_numero(1e-5));
    CHECK(cerca(lat_tensor_leer(normalizada, lat_lista_de(1, lat_numero(0))).como.numero,
                -0.999995),
          "normalizacion_capa centra y normaliza");
    LatValor dNorm = lat_tensor_normalizacion_capa_retro(
        lat_tensor_desde_lista(
            lat_lista_de(2, lat_numero(1), lat_numero(3)), lat_cadena("f64")),
        lat_tensor_unos(lat_lista_de(1, lat_numero(2)), lat_cadena("f64")),
        lat_numero(1e-5));
    CHECK(dNorm.tipo == LAT_TENSOR && dNorm.como.tensor->grado == 1,
          "normalizacion_capa_retro conserva forma");

    LatValor sumaRetro = lat_tensor_suma_total_retro(
        lat_tensor_desde_lista(
            lat_lista_de(3, lat_numero(1), lat_numero(2), lat_numero(3)),
            lat_cadena("f64")));
    CHECK(lat_tensor_suma_total(sumaRetro).como.numero == 3.0,
          "suma_total_retro devuelve unos");

    LatValor softmaxOut = lat_tensor_softmax(probs);
    CHECK(cerca(lat_tensor_suma_total(softmaxOut).como.numero, 1.0),
          "softmax normaliza filas");
    LatValor ce = lat_tensor_entropia_cruzada(
        softmaxOut,
        lat_tensor_desde_lista(lat_lista_de(1, lat_numero(1)),
                               lat_cadena("i32")));
    CHECK(cerca(ce.como.numero, 0.6931471805599453),
          "entropia_cruzada acepta indices i32");

    probar_error([&] {
        (void)lat_tensor_normalizacion_capa(
            lat_tensor_desde_lista(lat_lista_de(2, lat_numero(1), lat_numero(1)),
                                   lat_cadena("f64")),
            lat_numero(0));
    }, "eps", "normalizacion_capa rechaza eps cero");
    probar_error([&] {
        (void)lat_tensor_softmax(
            lat_tensor_ceros(lat_lista_de(2, lat_numero(0), lat_numero(3)),
                             lat_cadena("f64")));
    }, "dimensiones vacias", "softmax rechaza dimensiones vacias");
    probar_error([&] {
        LatValor mala = lat_tensor_ceros(forma2(2, 2), lat_cadena("f64"));
        LatValor b = lat_tensor_ceros(forma2(3, 2), lat_cadena("f64"));
        (void)lat_tensor_matmul_retro_a(mala, b,
                                        lat_tensor_ceros(forma2(2, 3),
                                                         lat_cadena("f64")));
    }, "dimensiones incompatibles", "matmul_retro_a valida gradiente C");

    limpiar();
}

// ---------------------------------------------------------------------------
// Direccion (proyeccion FFI, IA4)
// ---------------------------------------------------------------------------
static void prueba_direccion() {
    limpiar();
    LatValor base = lat_tensor_desde_lista(matriz2x3(0), lat_cadena("f64"));
    LatValor dir = lat_tensor_direccion(base);
    CHECK(dir.tipo == LAT_PUNTERO && dir.como.puntero != nullptr,
          "direccion devuelve LAT_PUNTERO no nulo");
    const double* p = (const double*)dir.como.puntero;
    CHECK(p[0] == 1.0 && p[1] == 2.0 && p[5] == 6.0,
          "direccion del tensor contiguo es base + desplazamiento");

    LatValor fila = lat_tensor_rebanar(base, lat_numero(0), lat_numero(1), lat_numero(2));
    LatValor dirFila = lat_tensor_direccion(fila);
    CHECK(dirFila.tipo == LAT_PUNTERO &&
              (const double*)dirFila.como.puntero == p + 3 &&
              ((const double*)dirFila.como.puntero)[0] == 4.0,
          "direccion de una vista suma su desplazamiento en elementos");

    LatValor f32 = lat_tensor_desde_lista(
        lat_lista_de(2, lat_lista_de(2, lat_numero(1), lat_numero(2)),
                     lat_lista_de(2, lat_numero(3), lat_numero(4))),
        lat_cadena("f32"));
    LatValor dir32 = lat_tensor_direccion(f32);
    float* p32 = (float*)dir32.como.puntero;
    CHECK(p32 != nullptr && p32[1] == 2.0f && p32[3] == 4.0f,
          "direccion usa el tamano de f32");
    p32[0] = 9.0f;
    CHECK(lee2(f32, 0, 0) == 9.0, "escribir via direccion se refleja en el tensor");

    probar_error([&] { (void)lat_tensor_direccion(lat_numero(1)); },
                 "tensor.direccion", "direccion sobre no-tensor");
    limpiar();
}

// ---------------------------------------------------------------------------
// Inferencia de transformers (IA8): embedding, atencion causal con cache KV,
// RMSNorm, argmax y muestreo determinista.
// ---------------------------------------------------------------------------
static void prueba_inferencia_transformer() {
    limpiar();

    // --- embedding --------------------------------------------------------
    LatValor pesos = lat_tensor_desde_lista(
        lat_lista_de(4,
            lat_lista_de(2, lat_numero(1), lat_numero(2)),
            lat_lista_de(2, lat_numero(3), lat_numero(4)),
            lat_lista_de(2, lat_numero(5), lat_numero(6)),
            lat_lista_de(2, lat_numero(7), lat_numero(8))),
        lat_cadena("f64"));
    LatValor emb = lat_tensor_embedding(
        pesos, lat_lista_de(3, lat_numero(2), lat_numero(0), lat_numero(3)));
    CHECK(emb.tipo == LAT_TENSOR && a_std_string(lat_tensor_tipo(emb)) == "f64",
          "embedding conserva f64");
    CHECK(a_std_string(lat_tensor_forma(emb)) == "[3, 2]",
          "embedding devuelve [L, D]");
    CHECK(lee2(emb, 0, 0) == 5.0 && lee2(emb, 0, 1) == 6.0 &&
              lee2(emb, 1, 0) == 1.0 && lee2(emb, 1, 1) == 2.0 &&
              lee2(emb, 2, 0) == 7.0 && lee2(emb, 2, 1) == 8.0,
          "embedding copia las filas indicadas");

    LatValor ids32 = lat_tensor_desde_lista(
        lat_lista_de(2, lat_numero(1), lat_numero(3)), lat_cadena("i32"));
    LatValor emb32 = lat_tensor_embedding(pesos, ids32);
    CHECK(lee2(emb32, 0, 0) == 3.0 && lee2(emb32, 1, 1) == 8.0,
          "embedding acepta indices i32");

    // pesos transpuestos (vista no contigua): [2,4]^T -> [4,2]
    LatValor base = lat_tensor_desde_lista(
        lat_lista_de(2,
            lat_lista_de(4, lat_numero(1), lat_numero(2), lat_numero(3), lat_numero(4)),
            lat_lista_de(4, lat_numero(5), lat_numero(6), lat_numero(7), lat_numero(8))),
        lat_cadena("f64"));
    LatValor pesosT = lat_tensor_transponer(base);
    LatValor embT = lat_tensor_embedding(pesosT, lat_lista_de(2, lat_numero(3), lat_numero(1)));
    CHECK(a_std_string(lat_tensor_forma(embT)) == "[2, 2]" &&
              lee2(embT, 0, 0) == 4.0 && lee2(embT, 0, 1) == 8.0 &&
              lee2(embT, 1, 0) == 2.0 && lee2(embT, 1, 1) == 6.0,
          "embedding funciona sobre pesos no contiguos");

    LatValor pesosF32 = lat_tensor_desde_lista(
        lat_lista_de(2,
            lat_lista_de(2, lat_numero(1), lat_numero(2)),
            lat_lista_de(2, lat_numero(3), lat_numero(4))),
        lat_cadena("f32"));
    LatValor embF32 = lat_tensor_embedding(pesosF32, lat_lista_de(1, lat_numero(1)));
    CHECK(a_std_string(lat_tensor_tipo(embF32)) == "f32" &&
              lee2(embF32, 0, 0) == 3.0 && lee2(embF32, 0, 1) == 4.0,
          "embedding f32 conserva el tipo");

    probar_error([&] {
        (void)lat_tensor_embedding(pesos, lat_lista_de(0));
    }, "vacias", "embedding rechaza secuencia vacia");
    probar_error([&] {
        (void)lat_tensor_embedding(pesos, lat_lista_de(1, lat_numero(4)));
    }, "fuera de rango", "embedding rechaza indice fuera de rango");
    probar_error([&] {
        (void)lat_tensor_embedding(pesos, lat_lista_de(1, lat_numero(1.5)));
    }, "fuera de rango", "embedding rechaza indice fraccionario");
    probar_error([&] {
        (void)lat_tensor_embedding(lat_tensor_desde_lista(lista3(1, 2, 3), lat_cadena("f64")),
                                   lat_lista_de(1, lat_numero(0)));
    }, "2-D", "embedding rechaza pesos 1-D");
    probar_error([&] {
        (void)lat_tensor_embedding(
            pesos,
            lat_tensor_desde_lista(lat_lista_de(1, lat_numero(0)), lat_cadena("f64")));
    }, "i32/i64", "embedding rechaza indices f64");
    probar_error([&] {
        (void)lat_tensor_embedding(pesos, lat_cadena("x"));
    }, "lista o un tensor", "embedding rechaza indices no validos");

    // --- atencion causal con cache KV ------------------------------------
    LatValor cacheK = lat_tensor_ceros(forma2(3, 2), lat_cadena("f64"));
    LatValor cacheV = lat_tensor_ceros(forma2(3, 2), lat_cadena("f64"));

    LatValor q0 = lat_tensor_desde_lista(lat_lista_de(1, lat_lista_de(2, lat_numero(1), lat_numero(0))),
                                         lat_cadena("f64"));
    LatValor k0 = lat_tensor_desde_lista(lat_lista_de(1, lat_lista_de(2, lat_numero(1), lat_numero(0))),
                                         lat_cadena("f64"));
    LatValor v0 = lat_tensor_desde_lista(lat_lista_de(1, lat_lista_de(2, lat_numero(2), lat_numero(4))),
                                         lat_cadena("f64"));
    LatValor at0 = lat_tensor_atencion_causal_cache(
        q0, k0, v0, cacheK, cacheV, lat_numero(0), lat_numero(1));
    CHECK(a_std_string(lat_tensor_forma(at0)) == "[1, 2]" &&
              cerca(lee2(at0, 0, 0), 2.0) && cerca(lee2(at0, 0, 1), 4.0),
          "atencion causal con una clave devuelve v");
    CHECK(lee2(cacheK, 0, 0) == 1.0 && lee2(cacheK, 0, 1) == 0.0 &&
              lee2(cacheV, 0, 0) == 2.0 && lee2(cacheV, 0, 1) == 4.0,
          "atencion escribe la fila 0 de la cache KV");

    LatValor q1 = lat_tensor_desde_lista(lat_lista_de(1, lat_lista_de(2, lat_numero(0), lat_numero(1))),
                                         lat_cadena("f64"));
    LatValor k1 = lat_tensor_desde_lista(lat_lista_de(1, lat_lista_de(2, lat_numero(0), lat_numero(1))),
                                         lat_cadena("f64"));
    LatValor v1 = lat_tensor_desde_lista(lat_lista_de(1, lat_lista_de(2, lat_numero(6), lat_numero(8))),
                                         lat_cadena("f64"));
    LatValor at1 = lat_tensor_atencion_causal_cache(
        q1, k1, v1, cacheK, cacheV, lat_numero(1), lat_numero(1));
    double e = std::exp(1.0 / std::sqrt(2.0));
    double p1 = e / (1.0 + e);
    double p0 = 1.0 / (1.0 + e);
    CHECK(cerca(lee2(at1, 0, 0), p0 * 2.0 + p1 * 6.0, 1e-9) &&
              cerca(lee2(at1, 0, 1), p0 * 4.0 + p1 * 8.0, 1e-9),
          "atencion incremental atiende contra la cache previa");
    CHECK(lee2(cacheK, 1, 1) == 1.0 && lee2(cacheV, 1, 0) == 6.0 &&
              lee2(cacheV, 1, 1) == 8.0,
          "atencion incremental agrega la nueva fila a la cache");

    // Causalidad y multi-cabeza: L=2, D=4, cabezas=2, Lmax=2, pos=0.
    LatValor qC = lat_tensor_desde_lista(
        lat_lista_de(2,
            lat_lista_de(4, lat_numero(1), lat_numero(0), lat_numero(1), lat_numero(0)),
            lat_lista_de(4, lat_numero(5), lat_numero(0), lat_numero(0), lat_numero(1))),
        lat_cadena("f64"));
    LatValor kC = lat_tensor_desde_lista(
        lat_lista_de(2,
            lat_lista_de(4, lat_numero(1), lat_numero(0), lat_numero(1), lat_numero(0)),
            lat_lista_de(4, lat_numero(0), lat_numero(1), lat_numero(1), lat_numero(0))),
        lat_cadena("f64"));
    LatValor vC = lat_tensor_desde_lista(
        lat_lista_de(2,
            lat_lista_de(4, lat_numero(10), lat_numero(0), lat_numero(1), lat_numero(2)),
            lat_lista_de(4, lat_numero(20), lat_numero(0), lat_numero(3), lat_numero(4))),
        lat_cadena("f64"));
    LatValor ck2 = lat_tensor_ceros(forma2(2, 4), lat_cadena("f64"));
    LatValor cv2 = lat_tensor_ceros(forma2(2, 4), lat_cadena("f64"));
    LatValor atC = lat_tensor_atencion_causal_cache(
        qC, kC, vC, ck2, cv2, lat_numero(0), lat_numero(2));
    CHECK(cerca(lee2(atC, 0, 0), 10.0) && cerca(lee2(atC, 0, 2), 1.0) &&
              cerca(lee2(atC, 0, 3), 2.0),
          "atencion causal: la primera consulta solo ve la primera clave");
    // cabeza 0: q=[5,0], k0=[1,0], k1=[0,1] -> score [5/sqrt2, 0]
    // cabeza 1: q=[0,1], k0=[1,0], k1=[1,0] -> empate -> media de v
    double p1h0 = 1.0 / (1.0 + std::exp(5.0 / std::sqrt(2.0)));
    double p0h0 = 1.0 - p1h0;
    CHECK(cerca(lee2(atC, 1, 0), p0h0 * 10.0 + p1h0 * 20.0, 1e-9) &&
              cerca(lee2(atC, 1, 1), 0.0, 1e-9) &&
              cerca(lee2(atC, 1, 2), 2.0, 1e-9) &&
              cerca(lee2(atC, 1, 3), 3.0, 1e-9),
          "atencion causal multi-cabeza separa cabezas y respeta mascara");
    CHECK(lee2(ck2, 1, 0) == 0.0 && lee2(ck2, 1, 1) == 1.0 &&
              lee2(cv2, 1, 0) == 20.0 && lee2(cv2, 1, 3) == 4.0,
          "atencion causal guarda todas las filas nuevas en la cache");

    // f32
    LatValor qF = lat_tensor_desde_lista(lat_lista_de(1, lat_lista_de(2, lat_numero(1), lat_numero(0))),
                                         lat_cadena("f32"));
    LatValor kF = lat_tensor_desde_lista(lat_lista_de(1, lat_lista_de(2, lat_numero(1), lat_numero(0))),
                                         lat_cadena("f32"));
    LatValor vF = lat_tensor_desde_lista(lat_lista_de(1, lat_lista_de(2, lat_numero(7), lat_numero(9))),
                                         lat_cadena("f32"));
    LatValor ckF = lat_tensor_ceros(forma2(2, 2), lat_cadena("f32"));
    LatValor cvF = lat_tensor_ceros(forma2(2, 2), lat_cadena("f32"));
    LatValor atF = lat_tensor_atencion_causal_cache(
        qF, kF, vF, ckF, cvF, lat_numero(0), lat_numero(1));
    CHECK(a_std_string(lat_tensor_tipo(atF)) == "f32" && lee2(atF, 0, 0) == 7.0 &&
              lee2(atF, 0, 1) == 9.0,
          "atencion causal funciona con f32");

    probar_error([&] {
        (void)lat_tensor_atencion_causal_cache(
            q1, k1, v1, cacheK, cacheV, lat_numero(1), lat_numero(3));
    }, "divisible entre cabezas", "atencion rechaza D no divisible entre cabezas");
    probar_error([&] {
        (void)lat_tensor_atencion_causal_cache(
            qC, kC, vC, ck2, cv2, lat_numero(1), lat_numero(2));
    }, "capacidad", "atencion rechaza posicion fuera de capacidad");
    probar_error([&] {
        LatValor q32 = lat_tensor_desde_lista(lat_lista_de(1, lat_lista_de(2, lat_numero(1), lat_numero(0))),
                                              lat_cadena("f32"));
        (void)lat_tensor_atencion_causal_cache(
            q32, k0, v0, cacheK, cacheV, lat_numero(0), lat_numero(1));
    }, "mismo tipo", "atencion rechaza tipos mezclados");
    probar_error([&] {
        LatValor nuevoK = lat_tensor_ceros(forma2(1, 2), lat_cadena("f64"));
        LatValor nuevoV = lat_tensor_ceros(forma2(1, 2), lat_cadena("f64"));
        (void)lat_tensor_atencion_causal_cache(
            q0, k0, v0, k0, nuevoV, lat_numero(0), lat_numero(1));
        (void)nuevoK;
    }, "compartir almacenamiento", "atencion rechaza cache aliasando k");
    probar_error([&] {
        (void)lat_tensor_atencion_causal_cache(
            lat_tensor_desde_lista(lat_lista_de(2, lat_numero(1), lat_numero(2)), lat_cadena("f64")),
            k0, v0, cacheK, cacheV, lat_numero(0), lat_numero(1));
    }, "2-D", "atencion rechaza q 1-D");

    // --- RMSNorm ----------------------------------------------------------
    LatValor xr = lat_tensor_desde_lista(
        lat_lista_de(2,
            lat_lista_de(2, lat_numero(3), lat_numero(4)),
            lat_lista_de(2, lat_numero(1), lat_numero(1))),
        lat_cadena("f64"));
    LatValor pr = lat_tensor_desde_lista(lista2(1, 2), lat_cadena("f64"));
    LatValor rn = lat_tensor_rmsnorm(xr, pr, lat_numero(1e-5));
    double inv0 = 1.0 / std::sqrt((9.0 + 16.0) / 2.0 + 1e-5);
    double inv1 = 1.0 / std::sqrt(1.0 + 1e-5);
    CHECK(a_std_string(lat_tensor_forma(rn)) == "[2, 2]" &&
              cerca(lee2(rn, 0, 0), 3.0 * inv0 * 1.0, 1e-12) &&
              cerca(lee2(rn, 0, 1), 4.0 * inv0 * 2.0, 1e-12) &&
              cerca(lee2(rn, 1, 0), 1.0 * inv1, 1e-12) &&
              cerca(lee2(rn, 1, 1), 2.0 * inv1, 1e-12),
          "rmsnorm normaliza por fila y aplica peso");
    LatValor x1 = lat_tensor_desde_lista(lista2(3, 4), lat_cadena("f64"));
    LatValor rn1 = lat_tensor_rmsnorm(x1, pr, lat_numero(1e-5));
    CHECK(cerca(lee1(rn1, 0), 3.0 * inv0, 1e-12) &&
              cerca(lee1(rn1, 1), 4.0 * inv0 * 2.0, 1e-12),
          "rmsnorm acepta tensores 1-D");

    probar_error([&] {
        LatValor pr32 = lat_tensor_desde_lista(lista2(1, 2), lat_cadena("f32"));
        (void)lat_tensor_rmsnorm(xr, pr32, lat_numero(1e-5));
    }, "mismo tipo", "rmsnorm rechaza tipos mezclados");
    probar_error([&] {
        LatValor mal = lat_tensor_desde_lista(lista3(1, 2, 3), lat_cadena("f64"));
        (void)lat_tensor_rmsnorm(xr, mal, lat_numero(1e-5));
    }, "coincidir", "rmsnorm rechaza peso con dimension distinta");
    probar_error([&] {
        (void)lat_tensor_rmsnorm(xr, pr, lat_numero(0));
    }, "eps", "rmsnorm rechaza eps cero");

    // --- argmax -----------------------------------------------------------
    LatValor lm = lat_tensor_desde_lista(
        lat_lista_de(4, lat_numero(0.5), lat_numero(2.0), lat_numero(2.0), lat_numero(-1)),
        lat_cadena("f64"));
    LatValor am = lat_tensor_argmax(lm);
    CHECK(am.tipo == LAT_NUMERO && am.como.numero == 1.0,
          "argmax devuelve el primer maximo");
    LatValor lm2 = lat_tensor_desde_lista(
        lat_lista_de(2,
            lat_lista_de(2, lat_numero(1), lat_numero(3)),
            lat_lista_de(2, lat_numero(4), lat_numero(2))),
        lat_cadena("f32"));
    LatValor am2 = lat_tensor_argmax(lm2);
    CHECK(am2.como.numero == 2.0, "argmax aplana tensores de grado > 1");
    probar_error([&] {
        (void)lat_tensor_argmax(lat_tensor_ceros(lat_lista_de(1, lat_numero(0)), lat_cadena("f64")));
    }, "vacio", "argmax rechaza tensor vacio");
    probar_error([&] {
        (void)lat_tensor_argmax(lat_tensor_desde_lista(lista2(1, 2), lat_cadena("i32")));
    }, "f32/f64", "argmax rechaza i32");

    // --- muestrear --------------------------------------------------------
    LatValor logits = lat_tensor_desde_lista(lista3(2.0, 1.5, 0.5), lat_cadena("f64"));

    // temperatura 0 = avaricioso y no consume RNG
    LatValor logitsG = lat_tensor_desde_lista(lista3(3.0, 1.0, 2.0), lat_cadena("f64"));
    lat_ia_semilla(lat_numero(99));
    LatValor g0 = lat_tensor_muestrear(logitsG, lat_numero(0.0), lat_numero(0),
                                       lat_numero(1.0), lat_numero(1.0), lat_nulo());
    LatValor siguio = lat_ia_aleatorio();
    lat_ia_semilla(lat_numero(99));
    LatValor directo = lat_ia_aleatorio();
    CHECK(g0.tipo == LAT_NUMERO && g0.como.numero == 0.0,
          "temperatura 0 devuelve el argmax");
    CHECK(siguio.como.numero == directo.como.numero,
          "temperatura 0 no consume el RNG");

    // top_k = 1 elige el maximo
    lat_ia_semilla(lat_numero(5));
    LatValor tk = lat_tensor_muestrear(logitsG, lat_numero(1.0), lat_numero(1),
                                       lat_numero(1.0), lat_numero(1.0), lat_nulo());
    CHECK(tk.como.numero == 0.0, "top_k=1 devuelve el token mas probable");

    // top_p muy bajo deja solo el maximo (renormaliza)
    LatValor logitsConf = lat_tensor_desde_lista(lista2(10.0, 0.0), lat_cadena("f64"));
    lat_ia_semilla(lat_numero(123));
    bool topPSiempre0 = true;
    for (int i = 0; i < 20; i++) {
        LatValor id = lat_tensor_muestrear(logitsConf, lat_numero(1.0), lat_numero(0),
                                           lat_numero(0.9), lat_numero(1.0), lat_nulo());
        if (id.tipo != LAT_NUMERO || id.como.numero != 0.0) topPSiempre0 = false;
    }
    CHECK(topPSiempre0, "top_p recorta y renormaliza sobre el nucleo");

    // penalizacion de repeticion
    LatValor logitsP = lat_tensor_desde_lista(lista2(5.0, 4.0), lat_cadena("f64"));
    LatValor pen0 = lat_tensor_muestrear(logitsP, lat_numero(0.0), lat_numero(0),
                                         lat_numero(1.0), lat_numero(1.2),
                                         lat_lista_de(1, lat_numero(0)));
    CHECK(pen0.como.numero == 0.0, "penalizacion divide logits positivos");
    LatValor penDup = lat_tensor_muestrear(
        logitsP, lat_numero(0.0), lat_numero(0), lat_numero(1.0), lat_numero(1.2),
        lat_lista_de(2, lat_numero(0), lat_numero(0)));
    CHECK(penDup.como.numero == 0.0,
          "penalizacion se aplica una sola vez por token unico");
    LatValor pen1 = lat_tensor_muestrear(logitsP, lat_numero(0.0), lat_numero(0),
                                         lat_numero(1.0), lat_numero(3.0),
                                         lat_lista_de(1, lat_numero(0)));
    CHECK(pen1.como.numero == 1.0, "penalizacion fuerte cambia el argmax");
    LatValor logitsN = lat_tensor_desde_lista(lista2(-2.0, -3.0), lat_cadena("f64"));
    LatValor penN = lat_tensor_muestrear(logitsN, lat_numero(0.0), lat_numero(0),
                                         lat_numero(1.0), lat_numero(2.0),
                                         lat_lista_de(1, lat_numero(0)));
    CHECK(penN.como.numero == 1.0, "penalizacion multiplica logits negativos");
    LatValor histTensor = lat_tensor_desde_lista(
        lat_lista_de(1, lat_numero(0)), lat_cadena("i32"));
    LatValor penT = lat_tensor_muestrear(logitsP, lat_numero(0.0), lat_numero(0),
                                         lat_numero(1.0), lat_numero(3.0), histTensor);
    CHECK(penT.como.numero == 1.0, "muestrear acepta historial como tensor i32");

    // determinismo con la misma semilla y diversidad
    std::vector<int> ids1, ids2;
    lat_ia_semilla(lat_numero(20260924));
    for (int i = 0; i < 40; i++) {
        LatValor id = lat_tensor_muestrear(logits, lat_numero(1.0), lat_numero(0),
                                           lat_numero(1.0), lat_numero(1.0), lat_nulo());
        ids1.push_back((int)id.como.numero);
    }
    lat_ia_semilla(lat_numero(20260924));
    for (int i = 0; i < 40; i++) {
        LatValor id = lat_tensor_muestrear(logits, lat_numero(1.0), lat_numero(0),
                                           lat_numero(1.0), lat_numero(1.0), lat_nulo());
        ids2.push_back((int)id.como.numero);
    }
    CHECK(ids1 == ids2, "muestrear es determinista con la misma semilla");
    bool diversos = false;
    for (int id : ids1) {
        if (id < 0 || id > 2) diversos = false;
        if (id != ids1[0]) diversos = true;
    }
    CHECK(diversos, "muestrear con temperatura explora varios tokens");

    // errores de muestreo
    probar_error([&] {
        (void)lat_tensor_muestrear(logits, lat_numero(-1), lat_numero(0),
                                   lat_numero(1.0), lat_numero(1.0), lat_nulo());
    }, "temperatura", "muestrear rechaza temperatura negativa");
    probar_error([&] {
        (void)lat_tensor_muestrear(logits, lat_numero(1), lat_numero(1.5),
                                   lat_numero(1.0), lat_numero(1.0), lat_nulo());
    }, "top_k", "muestrear rechaza top_k fraccionario");
    probar_error([&] {
        (void)lat_tensor_muestrear(logits, lat_numero(1), lat_numero(0),
                                   lat_numero(0.0), lat_numero(1.0), lat_nulo());
    }, "top_p", "muestrear rechaza top_p cero");
    probar_error([&] {
        (void)lat_tensor_muestrear(logits, lat_numero(1), lat_numero(0),
                                   lat_numero(1.5), lat_numero(1.0), lat_nulo());
    }, "top_p", "muestrear rechaza top_p mayor que 1");
    probar_error([&] {
        (void)lat_tensor_muestrear(logits, lat_numero(1), lat_numero(0),
                                   lat_numero(1.0), lat_numero(0.0), lat_nulo());
    }, "penalizacion", "muestrear rechaza penalizacion cero");
    probar_error([&] {
        (void)lat_tensor_muestrear(logits, lat_numero(1), lat_numero(0),
                                   lat_numero(1.0), lat_numero(1.0),
                                   lat_lista_de(1, lat_numero(3)));
    }, "historial", "muestrear rechaza historial fuera de rango");
    probar_error([&] {
        (void)lat_tensor_muestrear(logits, lat_numero(1), lat_numero(0),
                                   lat_numero(1.0), lat_numero(1.0), lat_cadena("x"));
    }, "historial", "muestrear rechaza historial de tipo invalido");
    probar_error([&] {
        LatValor logits2d = lat_tensor_desde_lista(
            lat_lista_de(2, lat_lista_de(2, lat_numero(1), lat_numero(2)),
                         lat_lista_de(2, lat_numero(3), lat_numero(4))),
            lat_cadena("f64"));
        (void)lat_tensor_muestrear(logits2d, lat_numero(1), lat_numero(0),
                                   lat_numero(1.0), lat_numero(1.0), lat_nulo());
    }, "1-D", "muestrear rechaza logits 2-D");
    probar_error([&] {
        LatValor vacio = lat_tensor_ceros(lat_lista_de(1, lat_numero(0)), lat_cadena("f64"));
        (void)lat_tensor_muestrear(vacio, lat_numero(1), lat_numero(0),
                                   lat_numero(1.0), lat_numero(1.0), lat_nulo());
    }, "vacios", "muestrear rechaza logits vacios");

    limpiar();
}

// ---------------------------------------------------------------------------
// Retropropagacion de transformer (IA9): broadcast, filas, embedding, rebana,
// RMSNorm y atencion causal (con comprobacion por diferencias finitas).
// ---------------------------------------------------------------------------
static void prueba_retro_transformer() {
    limpiar();

    LatValor a2 = lat_tensor_desde_lista(
        lat_lista_de(2, lat_lista_de(3, lat_numero(1), lat_numero(2), lat_numero(3)),
                     lat_lista_de(3, lat_numero(4), lat_numero(5), lat_numero(6))),
        lat_cadena("f64"));
    LatValor b3 = lat_tensor_desde_lista(
        lat_lista_de(3, lat_numero(10), lat_numero(20), lat_numero(30)),
        lat_cadena("f64"));
    LatValor g23 = lat_tensor_desde_lista(
        lat_lista_de(2, lat_lista_de(3, lat_numero(1), lat_numero(2), lat_numero(3)),
                     lat_lista_de(3, lat_numero(4), lat_numero(5), lat_numero(6))),
        lat_cadena("f64"));

    LatValor sra = lat_tensor_sumar_retro_a(a2, b3, g23);
    LatValor srb = lat_tensor_sumar_retro_b(a2, b3, g23);
    CHECK(a_std_string(lat_tensor_forma(sra)) == "[2, 3]" &&
              lee2(sra, 1, 2) == 6.0,
          "sumar_retro_a propaga el gradiente tal cual");
    CHECK(a_std_string(lat_tensor_forma(srb)) == "[3]" &&
              lee1(srb, 0) == 5.0 && lee1(srb, 1) == 7.0 && lee1(srb, 2) == 9.0,
          "sumar_retro_b suma las filas del vector broadcast");

    LatValor mra = lat_tensor_multiplicar_retro_a(a2, b3, g23);
    LatValor mrb = lat_tensor_multiplicar_retro_b(a2, b3, g23);
    CHECK(lee2(mra, 0, 0) == 10.0 && lee2(mra, 1, 2) == 180.0,
          "multiplicar_retro_a aplica el factor broadcast");
    CHECK(a_std_string(lat_tensor_forma(mrb)) == "[3]" &&
              lee1(mrb, 0) == 17.0 && lee1(mrb, 1) == 29.0 && lee1(mrb, 2) == 45.0,
          "multiplicar_retro_b suma filas ponderadas");

    LatValor av = lat_tensor_desde_lista(lista2(1, 2), lat_cadena("f64"));
    LatValor bm = lat_tensor_desde_lista(
        lat_lista_de(2, lat_lista_de(2, lat_numero(3), lat_numero(4)),
                     lat_lista_de(2, lat_numero(5), lat_numero(6))),
        lat_cadena("f64"));
    LatValor g22 = lat_tensor_unos(forma2(2, 2), lat_cadena("f64"));
    LatValor mraVec = lat_tensor_multiplicar_retro_a(av, bm, g22);
    LatValor mrbMat = lat_tensor_multiplicar_retro_b(av, bm, g22);
    CHECK(a_std_string(lat_tensor_forma(mraVec)) == "[2]" &&
              lee1(mraVec, 0) == 8.0 && lee1(mraVec, 1) == 10.0,
          "multiplicar_retro_a suma filas cuando A es el vector broadcast");
    CHECK(lee2(mrbMat, 0, 0) == 1.0 && lee2(mrbMat, 0, 1) == 2.0 &&
              lee2(mrbMat, 1, 0) == 1.0 && lee2(mrbMat, 1, 1) == 2.0,
          "multiplicar_retro_b con A vector broadcast escala por columna");

    LatValor t22 = lat_tensor_desde_lista(
        lat_lista_de(2, lat_lista_de(2, lat_numero(1), lat_numero(2)),
                     lat_lista_de(2, lat_numero(3), lat_numero(4))),
        lat_cadena("f64"));
    LatValor escalarA = lat_tensor_sumar_retro_a(lat_numero(2.0), t22, g22);
    LatValor escalarB = lat_tensor_multiplicar_retro_a(t22, lat_numero(2.0), g22);
    LatValor escalarGrad = lat_tensor_multiplicar_retro_b(t22, lat_numero(2.0), g22);
    CHECK(escalarA.tipo == LAT_NUMERO && escalarA.como.numero == 4.0,
          "sumar_retro_a con escalar devuelve la suma del gradiente");
    CHECK(a_std_string(lat_tensor_forma(escalarB)) == "[2, 2]" &&
              lee2(escalarB, 1, 1) == 2.0,
          "multiplicar_retro_a con escalar multiplica por el escalar");
    CHECK(escalarGrad.tipo == LAT_NUMERO && escalarGrad.como.numero == 10.0,
          "multiplicar_retro_b con escalar acumula a*grad");

    LatValor sf2 = lat_tensor_sumar_filas(a2);
    LatValor sf1 = lat_tensor_sumar_filas(b3);
    LatValor t3d = lat_tensor_desde_lista(
        lat_lista_de(2,
            lat_lista_de(2,
                lat_lista_de(2, lat_numero(1), lat_numero(2)),
                lat_lista_de(2, lat_numero(3), lat_numero(4))),
            lat_lista_de(2,
                lat_lista_de(2, lat_numero(5), lat_numero(6)),
                lat_lista_de(2, lat_numero(7), lat_numero(8)))),
        lat_cadena("f64"));
    LatValor sf3 = lat_tensor_sumar_filas(t3d);
    LatValor sfT = lat_tensor_sumar_filas(lat_tensor_transponer(a2));
    CHECK(a_std_string(lat_tensor_forma(sf2)) == "[3]" &&
              lee1(sf2, 0) == 5.0 && lee1(sf2, 1) == 7.0 && lee1(sf2, 2) == 9.0,
          "sumar_filas suma las filas 2-D");
    CHECK(lee1(sf1, 2) == 30.0, "sumar_filas sobre 1-D devuelve una copia");
    CHECK(lee1(sf3, 0) == 16.0 && lee1(sf3, 1) == 20.0,
          "sumar_filas suma todas las dimensiones iniciales");
    CHECK(a_std_string(lat_tensor_forma(sfT)) == "[2]" &&
              lee1(sfT, 0) == 6.0 && lee1(sfT, 1) == 15.0,
          "sumar_filas respeta vistas no contiguas");

    // --- embedding_retro --------------------------------------------------
    LatValor pesos = lat_tensor_desde_lista(
        lat_lista_de(4,
            lat_lista_de(2, lat_numero(1), lat_numero(2)),
            lat_lista_de(2, lat_numero(3), lat_numero(4)),
            lat_lista_de(2, lat_numero(5), lat_numero(6)),
            lat_lista_de(2, lat_numero(7), lat_numero(8))),
        lat_cadena("f64"));
    LatValor gradEmb = lat_tensor_desde_lista(
        lat_lista_de(3,
            lat_lista_de(2, lat_numero(1), lat_numero(2)),
            lat_lista_de(2, lat_numero(3), lat_numero(4)),
            lat_lista_de(2, lat_numero(5), lat_numero(6))),
        lat_cadena("f64"));
    LatValor demb = lat_tensor_embedding_retro(
        pesos, lat_lista_de(3, lat_numero(2), lat_numero(0), lat_numero(2)), gradEmb);
    CHECK(a_std_string(lat_tensor_forma(demb)) == "[4, 2]" &&
              a_std_string(lat_tensor_tipo(demb)) == "f64",
          "embedding_retro conserva forma y tipo de pesos");
    CHECK(lee2(demb, 0, 0) == 3.0 && lee2(demb, 0, 1) == 4.0 &&
              lee2(demb, 1, 0) == 0.0 && lee2(demb, 1, 1) == 0.0 &&
              lee2(demb, 2, 0) == 6.0 && lee2(demb, 2, 1) == 8.0 &&
              lee2(demb, 3, 0) == 0.0 && lee2(demb, 3, 1) == 0.0,
          "embedding_retro acumula filas repetidas y deja ceros el resto");

    LatValor gradEmbBase = lat_tensor_desde_lista(
        lat_lista_de(2,
            lat_lista_de(3, lat_numero(1), lat_numero(3), lat_numero(5)),
            lat_lista_de(3, lat_numero(2), lat_numero(4), lat_numero(6))),
        lat_cadena("f64"));
    LatValor dembT = lat_tensor_embedding_retro(
        pesos, lat_tensor_desde_lista(lista3(2, 0, 2), lat_cadena("i32")),
        lat_tensor_transponer(gradEmbBase));
    CHECK(lee2(dembT, 0, 0) == 3.0 && lee2(dembT, 2, 1) == 8.0,
          "embedding_retro acepta indices i32 y gradiente no contiguo");

    // --- rebanar_retro ----------------------------------------------------
    LatValor ref = lat_tensor_ceros(forma2(4, 2), lat_cadena("f64"));
    LatValor gradReb = lat_tensor_desde_lista(
        lat_lista_de(2, lat_lista_de(2, lat_numero(7), lat_numero(8)),
                     lat_lista_de(2, lat_numero(9), lat_numero(10))),
        lat_cadena("f64"));
    LatValor dreb = lat_tensor_rebanar_retro(ref, lat_numero(1), gradReb);
    CHECK(a_std_string(lat_tensor_forma(dreb)) == "[4, 2]" &&
              lee2(dreb, 0, 0) == 0.0 && lee2(dreb, 1, 0) == 7.0 &&
              lee2(dreb, 2, 1) == 10.0 && lee2(dreb, 3, 1) == 0.0,
          "rebanar_retro copia el gradiente en el rango y deja ceros fuera");
    LatValor gradVacio = lat_tensor_ceros(forma2(0, 2), lat_cadena("f64"));
    LatValor drebVacio = lat_tensor_rebanar_retro(ref, lat_numero(3), gradVacio);
    CHECK(a_std_string(lat_tensor_forma(drebVacio)) == "[4, 2]" &&
              lee2(drebVacio, 2, 1) == 0.0,
          "rebanar_retro acepta un gradiente vacio [0, D]");

    // --- rmsnorm_retro (diferencias finitas) ------------------------------
    const double xvals[6] = {0.5, -1.0, 2.0, 1.5, 0.0, -0.5};
    const double pvals[3] = {1.2, 0.8, -0.3};
    const double gvals[6] = {0.3, -0.7, 1.1, -0.2, 0.9, 0.4};
    LatValor xrms = lat_tensor_desde_lista(
        lat_lista_de(2,
            lat_lista_de(3, lat_numero(0.5), lat_numero(-1.0), lat_numero(2.0)),
            lat_lista_de(3, lat_numero(1.5), lat_numero(0.0), lat_numero(-0.5))),
        lat_cadena("f64"));
    LatValor prms = lat_tensor_desde_lista(
        lat_lista_de(3, lat_numero(1.2), lat_numero(0.8), lat_numero(-0.3)),
        lat_cadena("f64"));
    LatValor grms = lat_tensor_desde_lista(
        lat_lista_de(2,
            lat_lista_de(3, lat_numero(0.3), lat_numero(-0.7), lat_numero(1.1)),
            lat_lista_de(3, lat_numero(-0.2), lat_numero(0.9), lat_numero(0.4))),
        lat_cadena("f64"));
    LatValor listaRms = lat_tensor_rmsnorm_retro(xrms, prms, grms, lat_numero(1e-5));
    CHECK(listaRms.tipo == LAT_LISTA && listaRms.como.lista->longitud == 2 &&
              listaRms.como.lista->datos[0].tipo == LAT_TENSOR &&
              listaRms.como.lista->datos[1].tipo == LAT_TENSOR,
          "rmsnorm_retro devuelve la lista [dx, dpeso]");
    LatValor dxrms = listaRms.como.lista->datos[0];
    LatValor dprms = listaRms.como.lista->datos[1];
    CHECK(a_std_string(lat_tensor_forma(dxrms)) == "[2, 3]" &&
              a_std_string(lat_tensor_forma(dprms)) == "[3]",
          "rmsnorm_retro conserva las formas de x y peso");
    auto perdidaRms = [&](const std::vector<double>& xv,
                          const std::vector<double>& pv) {
        double loss = 0.0;
        for (int i = 0; i < 2; i++) {
            double suma = 0.0;
            for (int d = 0; d < 3; d++) {
                double v = xv[i * 3 + d];
                suma += v * v;
            }
            double inv = 1.0 / std::sqrt(suma / 3.0 + 1e-5);
            for (int d = 0; d < 3; d++)
                loss += (xv[i * 3 + d] * inv * pv[d]) * gvals[i * 3 + d];
        }
        return loss;
    };
    std::vector<double> xv(xvals, xvals + 6), pv(pvals, pvals + 3);
    bool dxOk = true, dpOk = true;
    for (int i = 0; i < 6; i++) {
        double eps = 1e-6;
        std::vector<double> mas = xv, menos = xv;
        mas[i] += eps;
        menos[i] -= eps;
        double num = (perdidaRms(mas, pv) - perdidaRms(menos, pv)) / (2 * eps);
        if (!cerca(lee2(dxrms, i / 3, i % 3), num, 1e-5)) dxOk = false;
    }
    for (int i = 0; i < 3; i++) {
        double eps = 1e-6;
        std::vector<double> mas = pv, menos = pv;
        mas[i] += eps;
        menos[i] -= eps;
        double num = (perdidaRms(xv, mas) - perdidaRms(xv, menos)) / (2 * eps);
        if (!cerca(lee1(dprms, i), num, 1e-5)) dpOk = false;
    }
    CHECK(dxOk, "rmsnorm_retro dx coincide con diferencias finitas");
    CHECK(dpOk, "rmsnorm_retro dpeso coincide con diferencias finitas");

    // --- atencion_causal_retro (diferencias finitas) ----------------------
    const int L = 3, D = 4, H = 2;
    const double qvals[12] = {0.2, -0.4, 0.7, 0.1, -0.3, 0.5, 0.2, -0.6,
                              0.9, 0.0, -0.2, 0.4};
    const double kvals[12] = {0.1, 0.3, -0.5, 0.2, 0.6, -0.1, 0.4, 0.0,
                              0.2, 0.5, 0.3, -0.4};
    const double vvals[12] = {1.0, -0.5, 0.2, 0.3, -0.2, 0.8, 0.1, -0.7,
                              0.5, 0.4, -0.3, 0.6};
    const double agvals[12] = {0.3, -0.2, 0.5, 0.1, -0.4, 0.7, 0.2, -0.6,
                               0.8, 0.2, -0.1, 0.4};
    LatValor qa = lat_tensor_desde_lista(
        lat_lista_de(3,
            lat_lista_de(4, lat_numero(0.2), lat_numero(-0.4), lat_numero(0.7), lat_numero(0.1)),
            lat_lista_de(4, lat_numero(-0.3), lat_numero(0.5), lat_numero(0.2), lat_numero(-0.6)),
            lat_lista_de(4, lat_numero(0.9), lat_numero(0.0), lat_numero(-0.2), lat_numero(0.4))),
        lat_cadena("f64"));
    LatValor ka = lat_tensor_desde_lista(
        lat_lista_de(3,
            lat_lista_de(4, lat_numero(0.1), lat_numero(0.3), lat_numero(-0.5), lat_numero(0.2)),
            lat_lista_de(4, lat_numero(0.6), lat_numero(-0.1), lat_numero(0.4), lat_numero(0.0)),
            lat_lista_de(4, lat_numero(0.2), lat_numero(0.5), lat_numero(0.3), lat_numero(-0.4))),
        lat_cadena("f64"));
    LatValor va = lat_tensor_desde_lista(
        lat_lista_de(3,
            lat_lista_de(4, lat_numero(1.0), lat_numero(-0.5), lat_numero(0.2), lat_numero(0.3)),
            lat_lista_de(4, lat_numero(-0.2), lat_numero(0.8), lat_numero(0.1), lat_numero(-0.7)),
            lat_lista_de(4, lat_numero(0.5), lat_numero(0.4), lat_numero(-0.3), lat_numero(0.6))),
        lat_cadena("f64"));
    LatValor ga = lat_tensor_desde_lista(
        lat_lista_de(3,
            lat_lista_de(4, lat_numero(0.3), lat_numero(-0.2), lat_numero(0.5), lat_numero(0.1)),
            lat_lista_de(4, lat_numero(-0.4), lat_numero(0.7), lat_numero(0.2), lat_numero(-0.6)),
            lat_lista_de(4, lat_numero(0.8), lat_numero(0.2), lat_numero(-0.1), lat_numero(0.4))),
        lat_cadena("f64"));
    LatValor listaAt = lat_tensor_atencion_causal_retro(
        qa, ka, va, ga, lat_numero(H));
    CHECK(listaAt.tipo == LAT_LISTA && listaAt.como.lista->longitud == 3,
          "atencion_causal_retro devuelve la lista [dq, dk, dv]");
    LatValor dqa = listaAt.como.lista->datos[0];
    LatValor dka = listaAt.como.lista->datos[1];
    LatValor dva = listaAt.como.lista->datos[2];
    CHECK(a_std_string(lat_tensor_forma(dqa)) == "[3, 4]" &&
              a_std_string(lat_tensor_forma(dka)) == "[3, 4]" &&
              a_std_string(lat_tensor_forma(dva)) == "[3, 4]",
          "atencion_causal_retro conserva la forma [L, D]");
    auto perdidaAtencion = [&](const std::vector<double>& qmv,
                               const std::vector<double>& kmv,
                               const std::vector<double>& vmv) {
        double loss = 0.0;
        int hd = D / H;
        double escala = 1.0 / std::sqrt((double)hd);
        for (int i = 0; i < L; i++) {
            for (int h = 0; h < H; h++) {
                int base = h * hd;
                std::vector<double> pesos(i + 1);
                double maximo = -1e300;
                for (int j = 0; j <= i; j++) {
                    double dot = 0.0;
                    for (int d = 0; d < hd; d++)
                        dot += qmv[i * D + base + d] * kmv[j * D + base + d];
                    pesos[j] = dot * escala;
                    if (j == 0 || pesos[j] > maximo) maximo = pesos[j];
                }
                double suma = 0.0;
                for (int j = 0; j <= i; j++) {
                    pesos[j] = std::exp(pesos[j] - maximo);
                    suma += pesos[j];
                }
                for (int j = 0; j <= i; j++) pesos[j] /= suma;
                for (int d = 0; d < hd; d++) {
                    double out = 0.0;
                    for (int j = 0; j <= i; j++) out += pesos[j] * vmv[j * D + base + d];
                    loss += out * agvals[i * D + base + d];
                }
            }
        }
        return loss;
    };
    std::vector<double> qv(qvals, qvals + 12), kv(kvals, kvals + 12),
        vv(vvals, vvals + 12);
    bool dqOk = true, dkOk = true, dvOk = true;
    double eps = 1e-6;
    for (int i = 0; i < 12; i++) {
        int f = i / D, c = i % D;
        std::vector<double> qmas = qv, qmenos = qv, kmas = kv, kmenos = kv,
                            vmas = vv, vmenos = vv;
        qmas[i] += eps; qmenos[i] -= eps;
        if (!cerca(lee2(dqa, f, c),
                   (perdidaAtencion(qmas, kv, vv) - perdidaAtencion(qmenos, kv, vv)) / (2 * eps),
                   1e-5)) dqOk = false;
        kmas[i] += eps; kmenos[i] -= eps;
        if (!cerca(lee2(dka, f, c),
                   (perdidaAtencion(qv, kmas, vv) - perdidaAtencion(qv, kmenos, vv)) / (2 * eps),
                   1e-5)) dkOk = false;
        vmas[i] += eps; vmenos[i] -= eps;
        if (!cerca(lee2(dva, f, c),
                   (perdidaAtencion(qv, kv, vmas) - perdidaAtencion(qv, kv, vmenos)) / (2 * eps),
                   1e-5)) dvOk = false;
    }
    CHECK(dqOk, "atencion_causal_retro dq coincide con diferencias finitas");
    CHECK(dkOk, "atencion_causal_retro dk coincide con diferencias finitas");
    CHECK(dvOk, "atencion_causal_retro dv coincide con diferencias finitas");

    // Vistas transpuestas no contiguas: el gradiente depende de los valores lógicos.
    LatValor qTbase = lat_tensor_copiar(lat_tensor_transponer(qa));
    LatValor kTbase = lat_tensor_copiar(lat_tensor_transponer(ka));
    LatValor vTbase = lat_tensor_copiar(lat_tensor_transponer(va));
    LatValor qNoContig = lat_tensor_transponer(qTbase);
    LatValor kNoContig = lat_tensor_transponer(kTbase);
    LatValor vNoContig = lat_tensor_transponer(vTbase);
    CHECK(lat_tensor_es_contiguo(qNoContig).como.logico == 0,
          "la vista transpuesta usada en el test es no contigua");
    LatValor listaAtT = lat_tensor_atencion_causal_retro(
        qNoContig, kNoContig, vNoContig, ga, lat_numero(H));
    LatValor dqaT = listaAtT.como.lista->datos[0];
    LatValor dkaT = listaAtT.como.lista->datos[1];
    LatValor dvaT = listaAtT.como.lista->datos[2];
    CHECK(cerca(lee2(dqaT, 1, 2), lee2(dqa, 1, 2), 1e-12) &&
              cerca(lee2(dkaT, 2, 3), lee2(dka, 2, 3), 1e-12) &&
              cerca(lee2(dvaT, 0, 1), lee2(dva, 0, 1), 1e-12),
          "atencion_causal_retro acepta q/k/v no contiguos");

    // f32 en las nuevas operaciones
    LatValor a32 = lat_tensor_desde_lista(
        lat_lista_de(2, lat_lista_de(2, lat_numero(1), lat_numero(2)),
                     lat_lista_de(2, lat_numero(3), lat_numero(4))),
        lat_cadena("f32"));
    LatValor b32 = lat_tensor_desde_lista(lista2(5, 6), lat_cadena("f32"));
    LatValor sf32 = lat_tensor_sumar_filas(a32);
    LatValor mr32 = lat_tensor_multiplicar_retro_b(a32, b32,
                                                   lat_tensor_unos(forma2(2, 2), lat_cadena("f32")));
    CHECK(a_std_string(lat_tensor_tipo(sf32)) == "f32" &&
              a_std_string(lat_tensor_tipo(mr32)) == "f32" &&
              cerca(lee1(sf32, 0), 4.0) && cerca(lee1(mr32, 0), 4.0) &&
              cerca(lee1(mr32, 1), 6.0),
          "kernels retro conservan f32");

    // Errores capturables
    probar_error([&] {
        (void)lat_tensor_sumar_filas(
            lat_tensor_crear(lat_lista_de(0), lat_cadena("f64")));
    }, "grado >= 1",
                 "sumar_filas rechaza un tensor de grado 0");
    probar_error([&] {
        (void)lat_tensor_sumar_filas(lat_tensor_desde_lista(
            lat_lista_de(2, lat_numero(1), lat_numero(2)), lat_cadena("i32")));
    }, "f32/f64", "sumar_filas rechaza enteros");
    probar_error([&] {
        (void)lat_tensor_sumar_retro_a(
            lat_tensor_ceros(forma2(2, 3), lat_cadena("f64")),
            lat_tensor_ceros(lat_lista_de(1, lat_numero(2)), lat_cadena("f64")),
            lat_tensor_ceros(forma2(2, 3), lat_cadena("f64")));
    }, "broadcasting", "sumar_retro rechaza formas incompatibles");
    probar_error([&] {
        (void)lat_tensor_multiplicar_retro_b(a2, b3,
            lat_tensor_ceros(forma2(3, 2), lat_cadena("f64")));
    }, "gradiente", "multiplicar_retro_b valida la forma del gradiente");
    probar_error([&] {
        (void)lat_tensor_multiplicar_retro_a(a2, b3,
            lat_tensor_ceros(forma2(2, 3), lat_cadena("f32")));
    }, "tipos incompatibles", "multiplicar_retro_a valida tipos");
    probar_error([&] {
        (void)lat_tensor_sumar_retro_a(
            lat_numero(INFINITY), t22, g22);
    }, "finito", "sumar_retro rechaza escalar no finito");
    probar_error([&] {
        (void)lat_tensor_sumar_retro_a(lat_numero(1), lat_numero(2), g22);
    }, "al menos un tensor", "sumar_retro exige al menos un tensor");
    probar_error([&] {
        (void)lat_tensor_embedding_retro(
            pesos, lat_lista_de(1, lat_numero(4)),
            lat_tensor_ceros(forma2(1, 2), lat_cadena("f64")));
    }, "fuera de rango", "embedding_retro valida indices");
    probar_error([&] {
        (void)lat_tensor_embedding_retro(
            pesos, lat_lista_de(1, lat_numero(0)),
            lat_tensor_ceros(forma2(1, 3), lat_cadena("f64")));
    }, "2-D [L, D]", "embedding_retro valida la forma del gradiente");
    probar_error([&] {
        (void)lat_tensor_embedding_retro(
            pesos, lat_lista_de(1, lat_numero(0)),
            lat_tensor_ceros(forma2(1, 2), lat_cadena("f32")));
    }, "tipos incompatibles", "embedding_retro valida tipos");
    probar_error([&] {
        (void)lat_tensor_embedding_retro(
            pesos, lat_lista_de(0),
            lat_tensor_ceros(forma2(0, 2), lat_cadena("f64")));
    }, "vacias", "embedding_retro rechaza indices vacios");
    probar_error([&] {
        (void)lat_tensor_rebanar_retro(t22, lat_numero(2), gradReb);
    }, "no cabe", "rebanar_retro valida rango");
    probar_error([&] {
        (void)lat_tensor_rebanar_retro(ref, lat_numero(0),
            lat_tensor_ceros(forma2(2, 3), lat_cadena("f64")));
    }, "segunda dimension", "rebanar_retro valida D del gradiente");
    probar_error([&] {
        (void)lat_tensor_rebanar_retro(t3d, lat_numero(0),
            lat_tensor_ceros(forma2(1, 3), lat_cadena("f64")));
    }, "2-D", "rebanar_retro exige referencia 2-D");
    probar_error([&] {
        (void)lat_tensor_rmsnorm_retro(xrms, prms, grms, lat_numero(0));
    }, "eps", "rmsnorm_retro rechaza eps cero");
    probar_error([&] {
        (void)lat_tensor_rmsnorm_retro(
            xrms, prms, lat_tensor_ceros(forma2(2, 2), lat_cadena("f64")),
            lat_numero(1e-5));
    }, "misma forma", "rmsnorm_retro valida la forma del gradiente");
    probar_error([&] {
        (void)lat_tensor_rmsnorm_retro(
            xrms, prms, grms, lat_numero(INFINITY));
    }, "eps", "rmsnorm_retro rechaza eps no finito");
    probar_error([&] {
        (void)lat_tensor_atencion_causal_retro(qa, ka, va, ga, lat_numero(0));
    }, "cabezas", "atencion_causal_retro rechaza cabezas cero");
    probar_error([&] {
        (void)lat_tensor_atencion_causal_retro(qa, ka, va, ga, lat_numero(3));
    }, "divisible", "atencion_causal_retro valida D % cabezas");
    probar_error([&] {
        (void)lat_tensor_atencion_causal_retro(
            qa, ka, va, lat_tensor_ceros(forma2(3, 2), lat_cadena("f64")),
            lat_numero(H));
    }, "misma forma que q", "atencion_causal_retro valida forma de grad");
    probar_error([&] {
        (void)lat_tensor_atencion_causal_retro(
            lat_tensor_ceros(forma2(3, 4), lat_cadena("f32")), ka, va, ga,
            lat_numero(H));
    }, "mismo tipo", "atencion_causal_retro valida tipos");
    probar_error([&] {
        (void)lat_tensor_atencion_causal_retro(
            qa, ka, va, ga, lat_numero(-1));
    }, "negativos", "atencion_causal_retro rechaza cabezas negativas");

    limpiar();
}

static void prueba_llama_kernels() {
    limpiar();

    // --- RoPE (pares adyacentes, estilo Llama/GGUF) ------------------------
    LatValor x = lat_tensor_desde_lista(
        lat_lista_de(2,
            lat_lista_de(4, lat_numero(1), lat_numero(2), lat_numero(3), lat_numero(4)),
            lat_lista_de(4, lat_numero(0.5), lat_numero(-1), lat_numero(2), lat_numero(0))),
        lat_cadena("f64"));
    // cabezas=2 (hd=2), n_rot=2 => cada cabeza rota su unico par (j=0) con
    // theta = pos (base^0 = 1).
    LatValor y = lat_tensor_rope(
        x, lat_numero(1), lat_numero(2), lat_numero(2), lat_numero(10000.0));
    CHECK(a_std_string(lat_tensor_forma(y)) == "[2, 4]" &&
              a_std_string(lat_tensor_tipo(y)) == "f64",
          "rope conserva forma y tipo");
    bool ropeOk = true;
    double valoresX[2][4] = {{1.0, 2.0, 3.0, 4.0}, {0.5, -1.0, 2.0, 0.0}};
    for (int fila = 0; fila < 2; fila++) {
        double pos = 1.0 + fila;
        double theta = pos;
        double c = std::cos(theta), s = std::sin(theta);
        for (int cabeza = 0; cabeza < 2; cabeza++) {
            double x0 = valoresX[fila][cabeza * 2];
            double x1 = valoresX[fila][cabeza * 2 + 1];
            if (!cerca(lee2(y, fila, cabeza * 2), x0 * c - x1 * s, 1e-12) ||
                !cerca(lee2(y, fila, cabeza * 2 + 1), x0 * s + x1 * c, 1e-12))
                ropeOk = false;
        }
    }
    CHECK(ropeOk, "rope rota pares adyacentes por cabeza con theta = pos");

    // n_rot=4 con D=4, cabezas=1: j=0 usa theta=pos, j=1 usa theta=pos*base^(-1/2).
    LatValor xfila = lat_tensor_desde_lista(
        lat_lista_de(1, lat_lista_de(4, lat_numero(1), lat_numero(2), lat_numero(3), lat_numero(4))),
        lat_cadena("f64"));
    LatValor y4 = lat_tensor_rope(
        xfila, lat_numero(2), lat_numero(1), lat_numero(4), lat_numero(10000.0));
    bool rope4Ok = true;
    for (int j = 0; j < 2; j++) {
        double theta = 2.0 * std::pow(10000.0, -2.0 * j / 4.0);
        double c = std::cos(theta), s = std::sin(theta);
        double x0 = j == 0 ? 1.0 : 3.0;
        double x1 = j == 0 ? 2.0 : 4.0;
        if (!cerca(lee2(y4, 0, 2 * j), x0 * c - x1 * s, 1e-12) ||
            !cerca(lee2(y4, 0, 2 * j + 1), x0 * s + x1 * c, 1e-12))
            rope4Ok = false;
    }
    CHECK(rope4Ok, "rope n_rot=4 usa frecuencias base^(-2j/n_rot)");

    // n_rot=2 con D=4 deja sin rotar las dimensiones fuera de n_rot.
    LatValor yParcial = lat_tensor_rope(
        xfila, lat_numero(1), lat_numero(1), lat_numero(2), lat_numero(10000.0));
    double c1 = std::cos(1.0), s1 = std::sin(1.0);
    CHECK(cerca(lee2(yParcial, 0, 0), 1.0 * c1 - 2.0 * s1, 1e-12) &&
              cerca(lee2(yParcial, 0, 1), 1.0 * s1 + 2.0 * c1, 1e-12) &&
              lee2(yParcial, 0, 2) == 3.0 && lee2(yParcial, 0, 3) == 4.0,
          "rope copia sin cambios las dimensiones fuera de n_rot");

    // Entrada no contigua: transponer una base [4,2] da una vista [2,4].
    LatValor baseNoContig = lat_tensor_desde_lista(
        lat_lista_de(4,
            lat_lista_de(2, lat_numero(1), lat_numero(0.5)),
            lat_lista_de(2, lat_numero(2), lat_numero(-1)),
            lat_lista_de(2, lat_numero(3), lat_numero(2)),
            lat_lista_de(2, lat_numero(4), lat_numero(0))),
        lat_cadena("f64"));
    LatValor xTransp = lat_tensor_transponer(baseNoContig);
    CHECK(lat_tensor_es_contiguo(xTransp).como.logico == 0,
          "la vista transpuesta del test de rope es no contigua");
    LatValor yTransp = lat_tensor_rope(
        xTransp, lat_numero(1), lat_numero(2), lat_numero(2), lat_numero(10000.0));
    bool ropeTranspOk = true;
    for (int fila = 0; fila < 2; fila++)
        for (int c = 0; c < 4; c++)
            if (!cerca(lee2(yTransp, fila, c), lee2(y, fila, c), 1e-12))
                ropeTranspOk = false;
    CHECK(ropeTranspOk, "rope acepta x no contiguo");

    LatValor x32 = lat_tensor_desde_lista(
        lat_lista_de(1, lat_lista_de(2, lat_numero(1), lat_numero(2))),
        lat_cadena("f32"));
    LatValor y32 = lat_tensor_rope(
        x32, lat_numero(1), lat_numero(1), lat_numero(2), lat_numero(10000.0));
    CHECK(a_std_string(lat_tensor_tipo(y32)) == "f32" &&
              cerca(lee2(y32, 0, 0), (float)(std::cos(1.0) - 2.0 * std::sin(1.0)), 1e-6),
          "rope funciona con f32");
    CHECK(lee2(x, 0, 0) == 1.0 && lee2(x, 0, 1) == 2.0,
          "rope no modifica la entrada");

    probar_error([&] {
        (void)lat_tensor_rope(lat_tensor_desde_lista(lista2(1, 2), lat_cadena("f64")),
                              lat_numero(0), lat_numero(1), lat_numero(2), lat_numero(10000.0));
    }, "2-D", "rope rechaza x 1-D");
    probar_error([&] {
        (void)lat_tensor_rope(x, lat_numero(0), lat_numero(2), lat_numero(3), lat_numero(10000.0));
    }, "par", "rope rechaza n_rot impar");
    probar_error([&] {
        (void)lat_tensor_rope(x, lat_numero(0), lat_numero(2), lat_numero(4), lat_numero(10000.0));
    }, "n_rot", "rope rechaza n_rot mayor que la dimension por cabeza");
    probar_error([&] {
        (void)lat_tensor_rope(x, lat_numero(0), lat_numero(0), lat_numero(2), lat_numero(10000.0));
    }, "positivo", "rope rechaza cabezas cero");
    probar_error([&] {
        (void)lat_tensor_rope(x, lat_numero(0), lat_numero(2), lat_numero(2), lat_numero(0.0));
    }, "base", "rope rechaza base cero");
    probar_error([&] {
        (void)lat_tensor_rope(x, lat_numero(-1), lat_numero(2), lat_numero(2), lat_numero(10000.0));
    }, "negativos", "rope rechaza posicion negativa");

    // --- Atencion causal GQA con cache KV ---------------------------------
    // L=2, Dq=4, H=2 (hd=2); Dkv=2, Hkv=1 => ambas cabezas comparten la
    // misma cabeza KV. Lmax=4.
    LatValor qg = lat_tensor_desde_lista(
        lat_lista_de(2,
            lat_lista_de(4, lat_numero(1), lat_numero(0), lat_numero(0), lat_numero(1)),
            lat_lista_de(4, lat_numero(0), lat_numero(1), lat_numero(2), lat_numero(0))),
        lat_cadena("f64"));
    LatValor kg = lat_tensor_desde_lista(
        lat_lista_de(2,
            lat_lista_de(2, lat_numero(1), lat_numero(0)),
            lat_lista_de(2, lat_numero(0), lat_numero(1))),
        lat_cadena("f64"));
    LatValor vg = lat_tensor_desde_lista(
        lat_lista_de(2,
            lat_lista_de(2, lat_numero(10), lat_numero(20)),
            lat_lista_de(2, lat_numero(30), lat_numero(40))),
        lat_cadena("f64"));
    LatValor ckg = lat_tensor_ceros(forma2(4, 2), lat_cadena("f64"));
    LatValor cvg = lat_tensor_ceros(forma2(4, 2), lat_cadena("f64"));
    LatValor atg = lat_tensor_atencion_causal_gqa_cache(
        qg, kg, vg, ckg, cvg, lat_numero(0), lat_numero(2), lat_numero(1));
    CHECK(a_std_string(lat_tensor_forma(atg)) == "[2, 4]" &&
              a_std_string(lat_tensor_tipo(atg)) == "f64",
          "atencion GQA devuelve [L, Dq] del tipo de q");
    double sq = 1.0 / std::sqrt(2.0);
    double e1 = std::exp(sq);
    double p1_H0 = e1 / (1.0 + e1), p0_H0 = 1.0 / (1.0 + e1);
    double e2 = std::exp(2.0 * sq);
    double p0_H1 = e2 / (1.0 + e2), p1_H1 = 1.0 / (1.0 + e2);
    CHECK(cerca(lee2(atg, 0, 0), 10.0, 1e-9) && cerca(lee2(atg, 0, 1), 20.0, 1e-9) &&
              cerca(lee2(atg, 0, 2), 10.0, 1e-9) && cerca(lee2(atg, 0, 3), 20.0, 1e-9),
          "atencion GQA: en pos 0 ambas cabezas ven la primera clave KV");
    CHECK(cerca(lee2(atg, 1, 0), p0_H0 * 10.0 + p1_H0 * 30.0, 1e-9) &&
              cerca(lee2(atg, 1, 1), p0_H0 * 20.0 + p1_H0 * 40.0, 1e-9) &&
              cerca(lee2(atg, 1, 2), p0_H1 * 10.0 + p1_H1 * 30.0, 1e-9) &&
              cerca(lee2(atg, 1, 3), p0_H1 * 20.0 + p1_H1 * 40.0, 1e-9),
          "atencion GQA: cada cabeza de consulta atiende con su cabeza KV compartida");
    CHECK(lee2(ckg, 0, 0) == 1.0 && lee2(ckg, 0, 1) == 0.0 &&
              lee2(ckg, 1, 0) == 0.0 && lee2(ckg, 1, 1) == 1.0 &&
              lee2(cvg, 1, 0) == 30.0 && lee2(cvg, 1, 1) == 40.0,
          "atencion GQA escribe K/V en la cache en las posiciones correctas");

    // Incremental: pos=1 con L=1 debe reutilizar la fila 0 ya en cache.
    LatValor cki = lat_tensor_ceros(forma2(3, 2), lat_cadena("f64"));
    LatValor cvi = lat_tensor_ceros(forma2(3, 2), lat_cadena("f64"));
    LatValor q0i = lat_tensor_desde_lista(
        lat_lista_de(1, lat_lista_de(4, lat_numero(1), lat_numero(0), lat_numero(0), lat_numero(1))),
        lat_cadena("f64"));
    LatValor k0i = lat_tensor_desde_lista(
        lat_lista_de(1, lat_lista_de(2, lat_numero(1), lat_numero(0))), lat_cadena("f64"));
    LatValor v0i = lat_tensor_desde_lista(
        lat_lista_de(1, lat_lista_de(2, lat_numero(10), lat_numero(20))), lat_cadena("f64"));
    LatValor at0i = lat_tensor_atencion_causal_gqa_cache(
        q0i, k0i, v0i, cki, cvi, lat_numero(0), lat_numero(2), lat_numero(1));
    CHECK(cerca(lee2(at0i, 0, 0), 10.0, 1e-9) && cerca(lee2(at0i, 0, 2), 10.0, 1e-9),
          "atencion GQA incremental: paso 0");
    LatValor q1i = lat_tensor_desde_lista(
        lat_lista_de(1, lat_lista_de(4, lat_numero(0), lat_numero(1), lat_numero(2), lat_numero(0))),
        lat_cadena("f64"));
    LatValor k1i = lat_tensor_desde_lista(
        lat_lista_de(1, lat_lista_de(2, lat_numero(0), lat_numero(1))), lat_cadena("f64"));
    LatValor v1i = lat_tensor_desde_lista(
        lat_lista_de(1, lat_lista_de(2, lat_numero(30), lat_numero(40))), lat_cadena("f64"));
    LatValor at1i = lat_tensor_atencion_causal_gqa_cache(
        q1i, k1i, v1i, cki, cvi, lat_numero(1), lat_numero(2), lat_numero(1));
    CHECK(cerca(lee2(at1i, 0, 0), p0_H0 * 10.0 + p1_H0 * 30.0, 1e-9) &&
              cerca(lee2(at1i, 0, 2), p0_H1 * 10.0 + p1_H1 * 30.0, 1e-9) &&
              lee2(cki, 1, 1) == 1.0 && lee2(cvi, 1, 1) == 40.0,
          "atencion GQA incremental coincide con el calculo completo");

    // q/k/v no contiguos (vistas transpuestas).
    LatValor qTbase = lat_tensor_desde_lista(
        lat_lista_de(4,
            lat_lista_de(2, lat_numero(1), lat_numero(0)),
            lat_lista_de(2, lat_numero(0), lat_numero(1)),
            lat_lista_de(2, lat_numero(0), lat_numero(2)),
            lat_lista_de(2, lat_numero(1), lat_numero(0))),
        lat_cadena("f64"));
    LatValor qNoContig = lat_tensor_transponer(qTbase);  // [2,4] = qg
    LatValor ckNo = lat_tensor_ceros(forma2(4, 2), lat_cadena("f64"));
    LatValor cvNo = lat_tensor_ceros(forma2(4, 2), lat_cadena("f64"));
    LatValor atNo = lat_tensor_atencion_causal_gqa_cache(
        qNoContig, kg, vg, ckNo, cvNo, lat_numero(0), lat_numero(2), lat_numero(1));
    CHECK(cerca(lee2(atNo, 1, 1), lee2(atg, 1, 1), 1e-12) &&
              cerca(lee2(atNo, 1, 2), lee2(atg, 1, 2), 1e-12),
          "atencion GQA acepta q no contiguo");

    // f32
    LatValor q32g = lat_tensor_desde_lista(
        lat_lista_de(1, lat_lista_de(4, lat_numero(1), lat_numero(0), lat_numero(0), lat_numero(1))),
        lat_cadena("f32"));
    LatValor k32g = lat_tensor_desde_lista(
        lat_lista_de(1, lat_lista_de(2, lat_numero(1), lat_numero(0))), lat_cadena("f32"));
    LatValor v32g = lat_tensor_desde_lista(
        lat_lista_de(1, lat_lista_de(2, lat_numero(7), lat_numero(9))), lat_cadena("f32"));
    LatValor ck32 = lat_tensor_ceros(forma2(2, 2), lat_cadena("f32"));
    LatValor cv32 = lat_tensor_ceros(forma2(2, 2), lat_cadena("f32"));
    LatValor at32 = lat_tensor_atencion_causal_gqa_cache(
        q32g, k32g, v32g, ck32, cv32, lat_numero(0), lat_numero(2), lat_numero(1));
    CHECK(a_std_string(lat_tensor_tipo(at32)) == "f32" &&
              lee2(at32, 0, 0) == 7.0 && lee2(at32, 0, 2) == 7.0,
          "atencion GQA funciona con f32");

    probar_error([&] {
        (void)lat_tensor_atencion_causal_gqa_cache(
            qg, kg, vg, ckg, cvg, lat_numero(0), lat_numero(2), lat_numero(0));
    }, "positivos", "atencion GQA rechaza cabezas_kv cero");
    probar_error([&] {
        LatValor k8 = lat_tensor_ceros(forma2(2, 8), lat_cadena("f64"));
        LatValor v8 = lat_tensor_ceros(forma2(2, 8), lat_cadena("f64"));
        LatValor ck8 = lat_tensor_ceros(forma2(4, 8), lat_cadena("f64"));
        LatValor cv8 = lat_tensor_ceros(forma2(4, 8), lat_cadena("f64"));
        (void)lat_tensor_atencion_causal_gqa_cache(
            qg, k8, v8, ck8, cv8, lat_numero(0), lat_numero(2), lat_numero(4));
    }, "multiplo", "atencion GQA rechaza cabezas no multiplo de cabezas_kv");
    probar_error([&] {
        LatValor k6 = lat_tensor_ceros(forma2(2, 6), lat_cadena("f64"));
        LatValor v6 = lat_tensor_ceros(forma2(2, 6), lat_cadena("f64"));
        LatValor ck6 = lat_tensor_ceros(forma2(4, 6), lat_cadena("f64"));
        LatValor cv6 = lat_tensor_ceros(forma2(4, 6), lat_cadena("f64"));
        (void)lat_tensor_atencion_causal_gqa_cache(
            qg, k6, v6, ck6, cv6, lat_numero(0), lat_numero(2), lat_numero(2));
    }, "no coincide", "atencion GQA valida dimension por cabeza");
    probar_error([&] {
        (void)lat_tensor_atencion_causal_gqa_cache(
            qg, kg, vg, ckg, cvg, lat_numero(3), lat_numero(2), lat_numero(1));
    }, "capacidad", "atencion GQA valida capacidad de la cache");
    probar_error([&] {
        LatValor q4 = lat_tensor_ceros(forma2(4, 4), lat_cadena("f64"));
        LatValor k4 = lat_tensor_ceros(forma2(4, 2), lat_cadena("f64"));
        LatValor v4 = lat_tensor_ceros(forma2(4, 2), lat_cadena("f64"));
        (void)lat_tensor_atencion_causal_gqa_cache(
            q4, k4, v4, k4, v4, lat_numero(0), lat_numero(2), lat_numero(1));
    }, "compartir almacenamiento", "atencion GQA rechaza cache aliase k");
    probar_error([&] {
        (void)lat_tensor_atencion_causal_gqa_cache(
            q32g, k32g, v32g, ckg, cvg, lat_numero(0), lat_numero(2), lat_numero(1));
    }, "mismo tipo", "atencion GQA rechaza tipos mezclados");

    limpiar();
}

int main() {
    prueba_creacion_y_metadatos();
    prueba_vistas();
    prueba_operaciones();
    prueba_matmul();
    prueba_retropropagacion();
    prueba_direccion();
    prueba_reducciones();
    prueba_i32_i64_y_errores();
    prueba_ia_rng();
    prueba_inferencia_transformer();
    prueba_retro_transformer();
    prueba_llama_kernels();
    std::cout << "\nResultado: " << g_checks << " comprobaciones, "
              << g_fallos << " fallos.\n";
    return g_fallos == 0 ? 0 : 1;
}
