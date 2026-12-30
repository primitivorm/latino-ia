// test_lib_binario.cpp — PLAN_IA.md (IA2).
//
// Pruebas directas del runtime y de la librería nativa `binario`: tipo
// LatBytes, acceso little-endian, archivos con bytes NUL, mmap (con fallback
// a lectura copiada), rebanadas/vistas con cadena de propiedad en el GC,
// conversión UTF-8 acotada, direccion() y errores capturables. No mide fugas
// con Valgrind (eso hace tools/valgrind.sh); comprueba la semántica observable
// y que los errores se lancen con lat_lanzar_error (capturables con setjmp).

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <limits>
#include <string>

extern "C" {
#include "latino.h"
#include "libs/binario.h"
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

// Ejecuta una acción bajo un contexto de excepción nativo (mismo contrato que
// genera el codegen de intentar/atrapar) y guarda el mensaje capturado.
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

static std::string como_cadena_lat(LatValor v) {
    if (v.tipo != LAT_CADENA || !v.como.cadena) return "<no-cadena>";
    return std::string(v.como.cadena);
}

static void limpiar() {
    lat_liberar_todo();
    g_capturado = false;
    g_mensaje.clear();
}

// ---------------------------------------------------------------------------
// Creación, tipo, tamaño y verdad lógica
// ---------------------------------------------------------------------------
static void prueba_crear_y_tipo() {
    limpiar();
    LatValor b = lat_binario_crear(lat_numero(8));
    CHECK(b.tipo == LAT_BYTES, "crear devuelve LAT_BYTES");
    LatBytes* pb = b.como.bytes;
    CHECK(pb != nullptr, "el struct LatBytes no es nulo");
    CHECK(pb && pb->longitud == 8, "longitud 8");
    CHECK(pb && pb->propietario == LAT_BYTES_MALLOC, "dueño malloc");
    CHECK(pb && (reinterpret_cast<uintptr_t>(pb->datos) % LAT_ALINEACION_MEMORIA) == 0,
          "buffer alineado a 64 bytes");
    bool ceros = true;
    if (pb)
        for (size_t i = 0; i < 8; i++)
            if (pb->datos[i] != 0) ceros = false;
    CHECK(ceros, "crear inicializa a cero");

    LatValor t = lat_binario_tamanio(b);
    CHECK(t.tipo == LAT_NUMERO && t.como.numero == 8.0, "tamanio == 8");
    CHECK(lat_longitud(b).tipo == LAT_NUMERO && lat_longitud(b).como.numero == 8.0,
          "lat_longitud reconoce bytes");
    CHECK(como_cadena_lat(lat_tipo(b)) == "bytes", "tipo(b) == \"bytes\"");
    CHECK(a_std_string(b) == "<bytes 8>", "lat_a_cadena resume <bytes 8>");
    CHECK(lat_es_verdadero(b), "bytes no vacio es verdadero");

    LatValor vacio = lat_binario_crear(lat_numero(0));
    CHECK(vacio.tipo == LAT_BYTES && vacio.como.bytes && vacio.como.bytes->longitud == 0,
          "crear(0) produce bytes vacios");
    CHECK(vacio.como.bytes && vacio.como.bytes->datos != nullptr,
          "crear(0) tiene buffer valido");
    CHECK(!lat_es_verdadero(vacio), "bytes vacio es falso");
    CHECK(a_std_string(vacio) == "<bytes 0>", "resumen de bytes vacio");

    probar_error([] { (void)lat_binario_crear(lat_numero(-1)); },
                 "no se admiten valores negativos", "crear(-1)");
    probar_error([] { (void)lat_binario_crear(lat_numero(1.5)); },
                 "entero", "crear(1.5)");
    probar_error([] { (void)lat_binario_crear(lat_cadena("4")); },
                 "binario.crear", "crear con cadena");
    probar_error([] {
        double inf = std::numeric_limits<double>::infinity();
        (void)lat_binario_crear(lat_numero(inf));
    }, "finito", "crear(inf)");
    limpiar();
}

// ---------------------------------------------------------------------------
// Acceso little-endian y errores de rango/valor
// ---------------------------------------------------------------------------
static void prueba_le_roundtrip() {
    limpiar();
    LatValor b = lat_binario_crear(lat_numero(64));
    LatBytes* pb = b.como.bytes;

    lat_binario_escribir_u8(b, lat_numero(0), lat_numero(0xAB));
    lat_binario_escribir_u16(b, lat_numero(2), lat_numero(0x1234));
    lat_binario_escribir_u32(b, lat_numero(4), lat_numero(0x89ABCDEF));
    lat_binario_escribir_u64(b, lat_numero(8), lat_numero(4886718345.0));
    lat_binario_escribir_i32(b, lat_numero(16), lat_numero(-123456));
    lat_binario_escribir_i64(b, lat_numero(24), lat_numero(-9876543210.0));
    lat_binario_escribir_f32(b, lat_numero(32), lat_numero(1.5));
    lat_binario_escribir_f64(b, lat_numero(40), lat_numero(-2.25));

    // Orden little-endian en el buffer crudo.
    CHECK(pb->datos[0] == 0xAB, "u8 en byte 0");
    CHECK(pb->datos[2] == 0x34 && pb->datos[3] == 0x12, "u16 little-endian");
    CHECK(pb->datos[4] == 0xEF && pb->datos[5] == 0xCD &&
          pb->datos[6] == 0xAB && pb->datos[7] == 0x89, "u32 little-endian");
    CHECK(pb->datos[8] == 0x89 && pb->datos[9] == 0x67 &&
          pb->datos[10] == 0x45 && pb->datos[11] == 0x23,
          "u64 little-endian (bytes bajos)");
    CHECK(pb->datos[12] == 0x01 && pb->datos[15] == 0x00,
          "u64 little-endian (bytes altos)");
    CHECK(pb->datos[16] == 0xC0 && pb->datos[17] == 0x1D &&
          pb->datos[18] == 0xFE && pb->datos[19] == 0xFF,
          "i32 negativo en complemento a dos LE");

    CHECK(lat_binario_leer_u8(b, lat_numero(0)).como.numero == 0xAB, "leer_u8");
    CHECK(lat_binario_leer_u16(b, lat_numero(2)).como.numero == 0x1234, "leer_u16");
    CHECK(lat_binario_leer_u32(b, lat_numero(4)).como.numero == 0x89ABCDEF, "leer_u32");
    CHECK(lat_binario_leer_u64(b, lat_numero(8)).como.numero == 4886718345.0,
          "leer_u64");
    CHECK(lat_binario_leer_i32(b, lat_numero(16)).como.numero == -123456, "leer_i32");
    CHECK(lat_binario_leer_i64(b, lat_numero(24)).como.numero == -9876543210.0,
          "leer_i64");
    CHECK(lat_binario_leer_f32(b, lat_numero(32)).como.numero == 1.5, "leer_f32");
    CHECK(lat_binario_leer_f64(b, lat_numero(40)).como.numero == -2.25, "leer_f64");
    CHECK(lat_binario_leer_u32(b, lat_numero(16)).como.numero == 4294843840.0,
          "mismos bytes como u32");
    CHECK(lat_binario_leer_i32(b, lat_numero(4)).tipo == LAT_NUMERO,
          "leer_i32 devuelve numero");

    // Valores límite válidos.
    lat_binario_escribir_u8(b, lat_numero(48), lat_numero(255));
    CHECK(lat_binario_leer_u8(b, lat_numero(48)).como.numero == 255, "u8 maximo");
    lat_binario_escribir_i32(b, lat_numero(48), lat_numero(-2147483648.0));
    CHECK(lat_binario_leer_i32(b, lat_numero(48)).como.numero == -2147483648.0,
          "i32 minimo");
    lat_binario_escribir_i32(b, lat_numero(52), lat_numero(2147483647));
    CHECK(lat_binario_leer_i32(b, lat_numero(52)).como.numero == 2147483647.0,
          "i32 maximo");
    lat_binario_escribir_u64(b, lat_numero(48), lat_numero(9007199254740992.0));
    CHECK(lat_binario_leer_u64(b, lat_numero(48)).como.numero == 9007199254740992.0,
          "u64 2^53");
    lat_binario_escribir_i64(b, lat_numero(48), lat_numero(-9007199254740992.0));
    CHECK(lat_binario_leer_i64(b, lat_numero(48)).como.numero == -9007199254740992.0,
          "i64 -2^53");

    // Fuera de límites del buffer.
    probar_error([&] { (void)lat_binario_leer_u8(b, lat_numero(64)); },
                 "fuera", "leer_u8 al final");
    probar_error([&] { (void)lat_binario_leer_u16(b, lat_numero(63)); },
                 "fuera", "leer_u16 parcialmente fuera");
    probar_error([&] { (void)lat_binario_leer_u32(b, lat_numero(61)); },
                 "fuera", "leer_u32 fuera");
    probar_error([&] { (void)lat_binario_leer_u64(b, lat_numero(57)); },
                 "fuera", "leer_u64 fuera");
    probar_error([&] { (void)lat_binario_leer_f64(b, lat_numero(60)); },
                 "fuera", "leer_f64 fuera");
    probar_error([&] { (void)lat_binario_escribir_u16(b, lat_numero(63), lat_numero(1)); },
                 "fuera", "escribir_u16 fuera");
    probar_error([&] { (void)lat_binario_leer_u8(b, lat_numero(-1)); },
                 "negativos", "offset negativo");
    probar_error([&] { (void)lat_binario_leer_u8(b, lat_numero(1.5)); },
                 "entero", "offset fraccionario");
    probar_error([&] { (void)lat_binario_leer_u8(lat_cadena("x"), lat_numero(0)); },
                 "bytes", "leer sobre no-bytes");

    // Valores invalidos al escribir.
    probar_error([&] { (void)lat_binario_escribir_u8(b, lat_numero(0), lat_numero(256)); },
                 "8 bits", "escribir_u8 256");
    probar_error([&] { (void)lat_binario_escribir_u8(b, lat_numero(0), lat_numero(-1)); },
                 "negativos", "escribir_u8 -1");
    probar_error([&] { (void)lat_binario_escribir_u16(b, lat_numero(0), lat_numero(65536)); },
                 "16 bits", "escribir_u16 65536");
    probar_error([&] { (void)lat_binario_escribir_u32(b, lat_numero(0), lat_numero(4294967296.0)); },
                 "32 bits", "escribir_u32 2^32");
    probar_error([&] {
        (void)lat_binario_escribir_u64(b, lat_numero(0), lat_numero(std::ldexp(1.0, 64)));
    }, "64 bits", "escribir_u64 2^64");
    probar_error([&] { (void)lat_binario_escribir_u16(b, lat_numero(0), lat_numero(1.5)); },
                 "entero", "escribir_u16 fraccionario");
    probar_error([&] { (void)lat_binario_escribir_i32(b, lat_numero(0), lat_numero(2147483648.0)); },
                 "32 bits", "escribir_i32 max+1");
    probar_error([&] { (void)lat_binario_escribir_i32(b, lat_numero(0), lat_numero(-2147483649.0)); },
                 "32 bits", "escribir_i32 min-1");
    probar_error([&] {
        (void)lat_binario_escribir_i64(b, lat_numero(0), lat_numero(std::ldexp(1.0, 63)));
    }, "64 bits", "escribir_i64 2^63");
    probar_error([&] { (void)lat_binario_escribir_f32(b, lat_numero(0), lat_numero(1e300)); },
                 "f32", "escribir_f32 fuera de rango");
    probar_error([&] { (void)lat_binario_escribir_f64(b, lat_numero(0), lat_cadena("x")); },
                 "número", "escribir_f64 no numero");
    limpiar();
}

// ---------------------------------------------------------------------------
// Copia, rebanadas y direccion()
// ---------------------------------------------------------------------------
static void prueba_copiar_rebanar_direccion() {
    limpiar();
    LatValor b = lat_binario_crear(lat_numero(10));
    for (int i = 0; i < 10; i++)
        lat_binario_escribir_u8(b, lat_numero(i), lat_numero(i));

    LatValor c = lat_binario_copiar(b);
    CHECK(c.tipo == LAT_BYTES && c.como.bytes != b.como.bytes, "copia es otro bloque");
    CHECK(c.como.bytes->propietario == LAT_BYTES_MALLOC, "copia es dueña");
    CHECK(lat_binario_tamanio(c).como.numero == 10.0, "tamanio de copia");
    lat_binario_escribir_u8(c, lat_numero(0), lat_numero(200));
    CHECK(lat_binario_leer_u8(b, lat_numero(0)).como.numero == 0,
          "mutar copia no afecta al original");
    lat_binario_escribir_u8(b, lat_numero(1), lat_numero(201));
    CHECK(lat_binario_leer_u8(c, lat_numero(1)).como.numero == 1,
          "mutar original no afecta a la copia");

    LatValor v = lat_binario_rebanar(b, lat_numero(2), lat_numero(5));
    CHECK(v.tipo == LAT_BYTES, "rebanar devuelve bytes");
    CHECK(v.como.bytes->propietario == LAT_BYTES_PRESTADO, "vista prestada");
    CHECK(v.como.bytes->origen == b.como.bytes, "vista apunta al dueño");
    CHECK(v.como.bytes->datos == b.como.bytes->datos + 2, "vista desplazada");
    CHECK(lat_binario_tamanio(v).como.numero == 5.0, "tamanio de vista");
    CHECK(lat_binario_leer_u8(v, lat_numero(0)).como.numero == 2, "vista lee byte 2");
    lat_binario_escribir_u8(v, lat_numero(0), lat_numero(77));
    CHECK(lat_binario_leer_u8(b, lat_numero(2)).como.numero == 77,
          "mutar vista se refleja en el dueño");

    LatValor v2 = lat_binario_rebanar(v, lat_numero(1), lat_numero(2));
    CHECK(v2.como.bytes->origen == b.como.bytes, "vista de vista apunta a la raiz");
    CHECK(v2.como.bytes->datos == b.como.bytes->datos + 3, "vista de vista desplazada");
    CHECK(lat_binario_tamanio(v2).como.numero == 2.0, "tamanio de vista de vista");
    lat_binario_escribir_u8(v2, lat_numero(0), lat_numero(88));
    CHECK(lat_binario_leer_u8(b, lat_numero(3)).como.numero == 88,
          "vista de vista escribe en el dueño");

    LatValor vacia = lat_binario_rebanar(b, lat_numero(10), lat_numero(0));
    CHECK(vacia.tipo == LAT_BYTES && lat_binario_tamanio(vacia).como.numero == 0.0,
          "rebanada vacia al final");

    LatValor dir = lat_binario_direccion(b);
    CHECK(dir.tipo == LAT_PUNTERO, "direccion devuelve LAT_PUNTERO");
    CHECK(dir.como.puntero == reinterpret_cast<void*>(b.como.bytes->datos),
          "direccion es el inicio del buffer");
    LatValor dirV = lat_binario_direccion(v);
    CHECK(dirV.tipo == LAT_PUNTERO &&
          dirV.como.puntero == reinterpret_cast<void*>(b.como.bytes->datos + 2),
          "direccion de vista apunta al inicio de la vista");
    probar_error([&] { (void)lat_binario_direccion(lat_numero(1)); },
                 "bytes", "direccion sobre no-bytes");

    probar_error([&] { (void)lat_binario_rebanar(b, lat_numero(8), lat_numero(3)); },
                 "fuera", "rebanar rango fuera");
    probar_error([&] { (void)lat_binario_rebanar(b, lat_numero(11), lat_numero(0)); },
                 "fuera", "rebanar inicio fuera");
    probar_error([&] { (void)lat_binario_rebanar(b, lat_numero(0), lat_numero(11)); },
                 "fuera", "rebanar largo fuera");
    probar_error([&] { (void)lat_binario_rebanar(b, lat_numero(-1), lat_numero(1)); },
                 "negativos", "rebanar inicio negativo");
    probar_error([&] { (void)lat_binario_rebanar(b, lat_numero(0), lat_numero(-1)); },
                 "negativos", "rebanar largo negativo");
    probar_error([&] { (void)lat_binario_rebanar(b, lat_numero(0), lat_numero(1.5)); },
                 "entero", "rebanar largo fraccionario");
    probar_error([&] { (void)lat_binario_rebanar(lat_nulo(), lat_numero(0), lat_numero(1)); },
                 "bytes", "rebanar sobre no-bytes");
    limpiar();
}

// ---------------------------------------------------------------------------
// Cadena <-> bytes y UTF-8 acotado
// ---------------------------------------------------------------------------
static void prueba_utf8() {
    limpiar();
    const char* texto = "hola " "\xC3\xB1" "and" "\xC3\xBA" " " "\xF0\x9F\x98\x80";
    LatValor sb = lat_binario_desde_cadena(lat_cadena(texto));
    CHECK(sb.tipo == LAT_BYTES && sb.como.bytes->longitud == 17,
          "desde_cadena conserva los 17 bytes UTF-8");
    CHECK(lat_binario_leer_u8(sb, lat_numero(5)).como.numero == 0xC3,
          "primer byte de UTF-8 multibyte");
    LatValor roda = lat_binario_a_cadena(sb, lat_numero(0), lat_numero(17));
    CHECK(roda.tipo == LAT_CADENA && como_cadena_lat(roda) == texto,
          "a_cadena de rango completo");
    LatValor media = lat_binario_a_cadena(sb, lat_numero(5), lat_numero(7));
    CHECK(como_cadena_lat(media) == "\xC3\xB1" "and" "\xC3\xBA",
          "a_cadena de subrango UTF-8 alineado");
    LatValor emoji = lat_binario_a_cadena(sb, lat_numero(13), lat_numero(4));
    CHECK(como_cadena_lat(emoji) == "\xF0\x9F\x98\x80", "a_cadena de emoji");

    // Sin asumir NUL en el inicio del rango: se extrae una subcadena en medio
    // de un buffer cuyo byte 5 no es NUL (es ' '); tampoco hay NUL final.
    LatValor frase = lat_binario_desde_cadena(lat_cadena("hola mundo"));
    LatValor mundo = lat_binario_a_cadena(frase, lat_numero(5), lat_numero(5));
    CHECK(como_cadena_lat(mundo) == "mundo", "a_cadena sin NUL intermedio");
    LatValor vacia = lat_binario_a_cadena(frase, lat_numero(10), lat_numero(0));
    CHECK(vacia.tipo == LAT_CADENA && como_cadena_lat(vacia).empty(),
          "a_cadena de rango vacio");

    // UTF-8 invalido: byte suelto 0xFF, multibyte truncado, sobrelongo y
    // sustituto (surrogate).
    LatValor malo = lat_binario_crear(lat_numero(3));
    lat_binario_escribir_u8(malo, lat_numero(0), lat_numero(65));
    lat_binario_escribir_u8(malo, lat_numero(1), lat_numero(0xFF));
    lat_binario_escribir_u8(malo, lat_numero(2), lat_numero(66));
    probar_error([&] { (void)lat_binario_a_cadena(malo, lat_numero(0), lat_numero(3)); },
                 "UTF-8", "a_cadena con byte 0xFF");

    LatValor truncado = lat_binario_desde_cadena(lat_cadena("\xC3\xB1"));
    probar_error([&] { (void)lat_binario_a_cadena(truncado, lat_numero(0), lat_numero(1)); },
                 "UTF-8", "a_cadena con multibyte truncado");

    LatValor sobrelongo = lat_binario_crear(lat_numero(2));
    lat_binario_escribir_u8(sobrelongo, lat_numero(0), lat_numero(0xC0));
    lat_binario_escribir_u8(sobrelongo, lat_numero(1), lat_numero(0x80));
    probar_error([&] { (void)lat_binario_a_cadena(sobrelongo, lat_numero(0), lat_numero(2)); },
                 "UTF-8", "a_cadena con sobrelongo");

    LatValor sustituto = lat_binario_crear(lat_numero(3));
    lat_binario_escribir_u8(sustituto, lat_numero(0), lat_numero(0xED));
    lat_binario_escribir_u8(sustituto, lat_numero(1), lat_numero(0xA0));
    lat_binario_escribir_u8(sustituto, lat_numero(2), lat_numero(0x80));
    probar_error([&] { (void)lat_binario_a_cadena(sustituto, lat_numero(0), lat_numero(3)); },
                 "UTF-8", "a_cadena con sustituto UTF-16");

    // NUL intermedio: se rechaza con error capturable (no se trunca en
    // silencio); un rango que lo evita se convierte bien.
    LatValor conNul = lat_binario_crear(lat_numero(4));
    lat_binario_escribir_u8(conNul, lat_numero(0), lat_numero(65));
    lat_binario_escribir_u8(conNul, lat_numero(1), lat_numero(0));
    lat_binario_escribir_u8(conNul, lat_numero(2), lat_numero(66));
    probar_error([&] { (void)lat_binario_a_cadena(conNul, lat_numero(0), lat_numero(4)); },
                 "NUL", "a_cadena con NUL intermedio");
    LatValor salto = lat_binario_a_cadena(conNul, lat_numero(2), lat_numero(1));
    CHECK(como_cadena_lat(salto) == "B", "a_cadena evita el rango con NUL");

    probar_error([&] { (void)lat_binario_a_cadena(frase, lat_numero(7), lat_numero(5)); },
                 "fuera", "a_cadena rango fuera");
    probar_error([&] { (void)lat_binario_a_cadena(frase, lat_numero(-1), lat_numero(1)); },
                 "negativos", "a_cadena inicio negativo");
    probar_error([&] { (void)lat_binario_a_cadena(frase, lat_numero(0), lat_numero(1.5)); },
                 "entero", "a_cadena largo fraccionario");
    probar_error([&] { (void)lat_binario_a_cadena(lat_nulo(), lat_numero(0), lat_numero(0)); },
                 "bytes", "a_cadena sobre no-bytes");
    probar_error([] { (void)lat_binario_desde_cadena(lat_numero(5)); },
                 "cadena", "desde_cadena con no-cadena");

    LatValor vaciaB = lat_binario_desde_cadena(lat_cadena(""));
    CHECK(vaciaB.tipo == LAT_BYTES && vaciaB.como.bytes->longitud == 0,
          "desde_cadena(\"\") da bytes vacios");
    LatValor vaciaS = lat_binario_a_cadena(vaciaB, lat_numero(0), lat_numero(0));
    CHECK(vaciaS.tipo == LAT_CADENA && como_cadena_lat(vaciaS).empty(),
          "a_cadena de bytes vacios");
    limpiar();
}

// ---------------------------------------------------------------------------
// Archivos binarios: round-trip con 0x00, sobrescritura, mmap grande y errores
// ---------------------------------------------------------------------------
static void prueba_archivos_y_mmap() {
    limpiar();
    const char* ruta = "_bint_unit_roundtrip.bin";
    const char* rutaGrande = "_bint_unit_grande.bin";
    std::remove(ruta);
    std::remove(rutaGrande);

    LatValor b = lat_binario_crear(lat_numero(16));
    lat_binario_escribir_u8(b, lat_numero(0), lat_numero(0));
    lat_binario_escribir_u8(b, lat_numero(1), lat_numero(0x41));
    lat_binario_escribir_u8(b, lat_numero(2), lat_numero(0));
    lat_binario_escribir_u8(b, lat_numero(3), lat_numero(0xFF));
    lat_binario_escribir_u8(b, lat_numero(4), lat_numero(0x7F));
    lat_binario_escribir_u32(b, lat_numero(8), lat_numero(0xDEADBEEF));
    lat_binario_escribir_u16(b, lat_numero(12), lat_numero(0x1234));

    LatValor r = lat_binario_escribir(lat_cadena(ruta), b);
    CHECK(r.tipo == LAT_NULO, "escribir devuelve nulo");

    LatValor c = lat_binario_leer(lat_cadena(ruta));
    CHECK(c.tipo == LAT_BYTES && lat_binario_tamanio(c).como.numero == 16.0,
          "leer devuelve 16 bytes");
    CHECK(c.como.bytes->propietario == LAT_BYTES_MALLOC, "leer es dueño malloc");
    CHECK(lat_binario_leer_u8(c, lat_numero(0)).como.numero == 0,
          "round-trip conserva 0x00 inicial");
    CHECK(lat_binario_leer_u8(c, lat_numero(1)).como.numero == 0x41,
          "round-trip byte A");
    CHECK(lat_binario_leer_u8(c, lat_numero(2)).como.numero == 0,
          "round-trip conserva 0x00 intermedio");
    CHECK(lat_binario_leer_u8(c, lat_numero(3)).como.numero == 0xFF,
          "round-trip 0xFF");
    CHECK(lat_binario_leer_u32(c, lat_numero(8)).como.numero == 0xDEADBEEF,
          "round-trip u32");
    CHECK(lat_binario_leer_u16(c, lat_numero(12)).como.numero == 0x1234,
          "round-trip u16");

    LatValor m = lat_binario_mapear(lat_cadena(ruta));
    CHECK(m.tipo == LAT_BYTES && lat_binario_tamanio(m).como.numero == 16.0,
          "mapear devuelve 16 bytes");
    CHECK(m.como.bytes->propietario == LAT_BYTES_MMAP,
          "mapear usa mmap/MapViewOfFile en archivo mapeable");
    CHECK(lat_binario_leer_u8(m, lat_numero(0)).como.numero == 0 &&
          lat_binario_leer_u8(m, lat_numero(3)).como.numero == 0xFF &&
          lat_binario_leer_u32(m, lat_numero(8)).como.numero == 0xDEADBEEF,
          "contenido mapeado coincide");

    // (La prueba de sobrescritura se hace tras liberar el mapeo: en Windows
    // una vista mapeada mantiene el archivo sin permitir reabrirlo para
    // escritura, aunque el handle original ya se haya cerrado.)

    // Archivo grande (> 2 MiB) mapeado.
    const size_t nGrande = 2u * 1024u * 1024u + 123u;
    LatValor g = lat_binario_crear(lat_numero(static_cast<double>(nGrande)));
    lat_binario_escribir_u8(g, lat_numero(0), lat_numero(0xAA));
    lat_binario_escribir_u8(g, lat_numero(1), lat_numero(0xBB));
    lat_binario_escribir_u8(g, lat_numero(4096), lat_numero(0xCC));
    lat_binario_escribir_u32(g, lat_numero(static_cast<double>(nGrande - 5)),
                             lat_numero(0x01020304));
    lat_binario_escribir_u8(g, lat_numero(static_cast<double>(nGrande - 1)),
                            lat_numero(0xDD));
    lat_binario_escribir(lat_cadena(rutaGrande), g);

    LatValor mg = lat_binario_mapear(lat_cadena(rutaGrande));
    CHECK(mg.tipo == LAT_BYTES, "mapear archivo grande");
    CHECK(mg.como.bytes->propietario == LAT_BYTES_MMAP,
          "archivo grande usa mmap");
    CHECK(lat_binario_tamanio(mg).como.numero == static_cast<double>(nGrande),
          "tamanio del archivo grande");
    CHECK(lat_binario_leer_u8(mg, lat_numero(0)).como.numero == 0xAA &&
          lat_binario_leer_u8(mg, lat_numero(4096)).como.numero == 0xCC,
          "lectura de bytes dispersos del mapa grande");
    CHECK(lat_binario_leer_u32(mg, lat_numero(static_cast<double>(nGrande - 5))).como.numero ==
              0x01020304,
          "lectura u32 cerca del final del mapa");
    CHECK(lat_binario_leer_u8(mg, lat_numero(static_cast<double>(nGrande - 1))).como.numero ==
              0xDD,
          "ultimo byte del mapa");
    probar_error([&] {
        (void)lat_binario_leer_u8(mg, lat_numero(static_cast<double>(nGrande)));
    }, "fuera", "lectura fuera del mapa grande");

    // Errores de E/S capturables.
    probar_error([] { (void)lat_binario_leer(lat_cadena("_bint_unit_no_existe_98765.bin")); },
                 "binario.leer", "leer archivo inexistente");
    probar_error([] { (void)lat_binario_mapear(lat_cadena("_bint_unit_no_existe_98765.bin")); },
                 "binario.", "mapear archivo inexistente");
    probar_error([&] {
        (void)lat_binario_escribir(lat_cadena("_bint_unit_no_dir_98765/f.bin"), b);
    }, "binario.escribir", "escribir en directorio inexistente");
    probar_error([] { (void)lat_binario_leer(lat_numero(1)); },
                 "binario.leer", "leer con ruta no-cadena");
    probar_error([&] { (void)lat_binario_escribir(lat_cadena(ruta), lat_numero(1)); },
                 "binario.escribir", "escribir con valor no-bytes");
    probar_error([&] { (void)lat_binario_escribir(lat_numero(1), b); },
                 "binario.escribir", "escribir con ruta no-cadena");

    // Liberar el mapeo antes de reabrir el mismo archivo para escritura.
    limpiar();
    LatValor corto = lat_binario_crear(lat_numero(2));
    lat_binario_escribir_u16(corto, lat_numero(0), lat_numero(0xBEEF));
    lat_binario_escribir(lat_cadena(ruta), corto);
    LatValor c2 = lat_binario_leer(lat_cadena(ruta));
    CHECK(lat_binario_tamanio(c2).como.numero == 2.0 &&
          lat_binario_leer_u16(c2, lat_numero(0)).como.numero == 0xBEEF,
          "sobrescribir trunca al nuevo tamano");

    std::remove(ruta);
    std::remove(rutaGrande);
    limpiar();
}

// ---------------------------------------------------------------------------
// GC: una vista mantiene vivo al dueño; al quedar ambos inalcanzables se
// liberan (el buffer crudo se libera solo para el propietario)
// ---------------------------------------------------------------------------
static void prueba_gc_vistas() {
    limpiar();
    size_t base = lat_registro_cantidad();
    LatValor b = lat_binario_crear(lat_numero(8));
    LatValor v = lat_binario_rebanar(b, lat_numero(2), lat_numero(4));
    CHECK(lat_registro_cantidad() == base + 2,
          "dueno y vista registran una entrada cada uno");
    lat_binario_escribir_u8(v, lat_numero(0), lat_numero(77));

    LatValor* raizVista[1] = { &v };
    lat_raices_empujar(raizVista, 1);
    lat_recoger(lat_nulo());
    lat_raices_sacar();
    CHECK(lat_registro_cantidad() == base + 2,
          "el barrido conserva al dueno por estar referenciado por la vista");
    CHECK(lat_binario_leer_u8(v, lat_numero(0)).como.numero == 77,
          "la vista sigue viva tras el barrido y comparte datos con el dueno");

    LatValor nulo = lat_nulo();
    LatValor* raizNula[1] = { &nulo };
    lat_raices_empujar(raizNula, 1);
    lat_recoger(lat_nulo());
    lat_raices_sacar();
    CHECK(lat_registro_cantidad() == base,
          "sin raices el barrido libera la vista y al dueno");
    limpiar();
}

int main() {
    prueba_crear_y_tipo();
    prueba_le_roundtrip();
    prueba_copiar_rebanar_direccion();
    prueba_utf8();
    prueba_archivos_y_mmap();
    prueba_gc_vistas();
    std::cout << "\nResultado: " << g_checks << " comprobaciones, "
              << g_fallos << " fallos.\n";
    return g_fallos == 0 ? 0 : 1;
}
