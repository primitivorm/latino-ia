// test_manifiesto.cpp
//
// Pruebas unitarias del esquema, valores predeterminados, validación y
// búsqueda de `latino.yaml` (input/PLAN_MANEJADOR_PAQUETES.md, fase P3).
//
// Cubre el ejemplo completo del plan, los valores predeterminados, nombres y
// versiones válidas/inválidas, rutas de entrada y salida, perfiles fuera de
// rango, claves desconocidas, `dependencias` (error explícito) y el
// descubrimiento del manifiesto desde directorios y archivos.

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include "manifiesto.h"

namespace fs = std::filesystem;

static int g_fallos = 0;
static int g_checks = 0;

#define CHECK(cond, msg)                                                        \
    do {                                                                        \
        ++g_checks;                                                             \
        if (!(cond)) {                                                          \
            ++g_fallos;                                                         \
            std::cerr << "  FALLO [linea " << __LINE__ << "]: " << msg << "\n"; \
        }                                                                       \
    } while (0)

static ResultadoManifiesto analizarOk(const std::string& texto,
                                      const char* nombreCaso) {
    ResultadoManifiesto resultado = analizarManifiesto(texto);
    ++g_checks;
    if (!resultado.ok) {
        ++g_fallos;
        std::cerr << "  FALLO [" << nombreCaso
                  << "]: se esperaba un manifiesto válido, pero falló: "
                  << formatearErrorManifiesto(resultado.error)
                  << "\n--- documento ---\n"
                  << texto << "\n";
    }
    return resultado;
}

static void esperarError(const char* nombre, const std::string& texto,
                         const std::string& fragmento, int lineaEsperada = 0) {
    ResultadoManifiesto resultado = analizarManifiesto(texto);
    ++g_checks;
    if (resultado.ok) {
        ++g_fallos;
        std::cerr << "  FALLO [" << nombre << "]: se esperaba un error, pero el "
                  << "manifiesto fue aceptado\n--- documento ---\n"
                  << texto << "\n";
        return;
    }

    ++g_checks;
    if (resultado.error.mensaje.find(fragmento) == std::string::npos) {
        ++g_fallos;
        std::cerr << "  FALLO [" << nombre << "]: el mensaje '"
                  << resultado.error.mensaje << "' no contiene '" << fragmento
                  << "'\n";
    }

    if (lineaEsperada != 0) {
        ++g_checks;
        if (resultado.error.linea != lineaEsperada) {
            ++g_fallos;
            std::cerr << "  FALLO [" << nombre
                      << "]: se esperaba el error en la línea " << lineaEsperada
                      << ", pero fue en la línea " << resultado.error.linea
                      << "\n";
        }
    }

    ++g_checks;
    if (resultado.error.columna <= 0) {
        ++g_fallos;
        std::cerr << "  FALLO [" << nombre
                  << "]: la columna reportada no es positiva\n";
    }

    ++g_checks;
    if (resultado.error.ruta != "latino.yaml") {
        ++g_fallos;
        std::cerr << "  FALLO [" << nombre
                  << "]: la ruta del error debería ser 'latino.yaml', fue '"
                  << resultado.error.ruta << "'\n";
    }
}

static std::string manifiestoConVersion(const std::string& version) {
    return "paquete:\n"
           "  nombre: paquete\n"
           "  version: \"" +
           version + "\"\n";
}

static std::string manifiestoConNombre(const std::string& nombre) {
    return "paquete:\n"
           "  nombre: \"" +
           nombre +
           "\"\n"
           "  version: 1.0.0\n";
}

static std::string manifiestoConEntrada(const std::string& entrada) {
    return "paquete:\n"
           "  nombre: paquete\n"
           "  version: 1.0.0\n"
           "objetivo:\n"
           "  entrada: " +
           entrada + "\n";
}

static std::string manifiestoConSalida(const std::string& salida) {
    return "paquete:\n"
           "  nombre: paquete\n"
           "  version: 1.0.0\n"
           "objetivo:\n"
           "  salida: " +
           salida + "\n";
}

static std::string manifiestoConPerfil(const std::string& bloque) {
    return "paquete:\n"
           "  nombre: paquete\n"
           "  version: 1.0.0\n"
           "perfiles:\n" +
           bloque;
}

// ---------------------------------------------------------------------------

static void prueba_manifiesto_completo() {
    // Ejemplo completo de la sección "Manifiesto latino.yaml" del plan.
    const std::string texto =
        "# Manifiesto del paquete. Subconjunto estricto de YAML, claves en español.\n"
        "paquete:\n"
        "  nombre: hola_mundo\n"
        "  version: 0.1.0\n"
        "  descripcion: \"Mi primer programa en Latino\"\n"
        "  autores:\n"
        "    - \"Ada Lovelace <ada@ejemplo.com>\"\n"
        "  licencia: MIT\n"
        "\n"
        "objetivo:\n"
        "  tipo: binario                 # binario | biblioteca\n"
        "  entrada: fuente/principal.lat\n"
        "  salida: hola_mundo\n"
        "\n"
        "perfiles:\n"
        "  depuracion:\n"
        "    optimizacion: 0\n"
        "    simbolos: cierto\n"
        "  produccion:\n"
        "    optimizacion: 2\n"
        "    simbolos: falso\n";

    ResultadoManifiesto resultado = analizarOk(texto, "completo");
    const Manifiesto& m = resultado.manifiesto;

    CHECK(m.ruta == "latino.yaml", "la ruta por defecto debería ser latino.yaml");
    CHECK(m.directorio == ".", "el directorio por defecto debería ser '.'");

    CHECK(m.paquete.nombre == "hola_mundo", "nombre mal leído");
    CHECK(m.paquete.version == "0.1.0", "versión mal leída");
    CHECK(m.paquete.descripcion == "Mi primer programa en Latino",
          "descripción mal leída");
    CHECK(m.paquete.autores.size() == 1, "debería haber un autor");
    if (m.paquete.autores.size() == 1) {
        CHECK(m.paquete.autores[0] == "Ada Lovelace <ada@ejemplo.com>",
              "autor mal leído");
    }
    CHECK(m.paquete.licencia == "MIT", "licencia mal leída");

    CHECK(!m.objetivo.biblioteca, "el objetivo debería ser binario");
    CHECK(m.objetivo.entrada == "fuente/principal.lat", "entrada mal leída");
    CHECK(m.objetivo.salida == "hola_mundo", "salida mal leída");

    CHECK(m.depuracion.optimizacion == 0,
          "optimización de depuración mal leída");
    CHECK(m.depuracion.simbolos, "depuración debería tener símbolos");
    CHECK(m.produccion.optimizacion == 2,
          "optimización de producción mal leída");
    CHECK(!m.produccion.simbolos, "producción no debería tener símbolos");
}

static void prueba_predeterminados() {
    const std::string texto =
        "paquete:\n"
        "  nombre: minimo\n"
        "  version: 1.0.0\n";

    ResultadoManifiesto resultado = analizarOk(texto, "predeterminados");
    const Manifiesto& m = resultado.manifiesto;

    CHECK(m.paquete.descripcion.empty(),
          "la descripción debería quedar vacía por defecto");
    CHECK(m.paquete.autores.empty(),
          "autores debería quedar vacío por defecto");
    CHECK(m.paquete.licencia.empty(),
          "la licencia debería quedar vacía por defecto");

    CHECK(!m.objetivo.biblioteca, "el objetivo por defecto es binario");
    CHECK(m.objetivo.entrada == "fuente/principal.lat",
          "la entrada por defecto de un binario es fuente/principal.lat");
    CHECK(m.objetivo.salida == "minimo",
          "la salida por defecto es el nombre del paquete");

    CHECK(m.depuracion.optimizacion == 0,
          "depuración: optimización 0 por defecto");
    CHECK(m.depuracion.simbolos, "depuración: símbolos activos por defecto");
    CHECK(m.produccion.optimizacion == 2,
          "producción: optimización 2 por defecto");
    CHECK(!m.produccion.simbolos, "producción: sin símbolos por defecto");

    // `objetivo:` y `perfiles:` vacíos equivalen a no declararlos.
    ResultadoManifiesto vacios = analizarOk(
        "paquete:\n"
        "  nombre: vacios\n"
        "  version: 1.0.0\n"
        "objetivo:\n"
        "perfiles:\n",
        "mapas_vacios");
    CHECK(vacios.ok, "los mapas opcionales vacíos deberían ser válidos");
    CHECK(!vacios.manifiesto.objetivo.biblioteca,
          "objetivo vacío mantiene el tipo binario");
    CHECK(vacios.manifiesto.objetivo.entrada == "fuente/principal.lat",
          "objetivo vacío mantiene la entrada predeterminada");
    CHECK(vacios.manifiesto.depuracion.optimizacion == 0 &&
              vacios.manifiesto.depuracion.simbolos,
          "perfiles vacío mantiene los valores de depuración");
    CHECK(vacios.manifiesto.produccion.optimizacion == 2 &&
              !vacios.manifiesto.produccion.simbolos,
          "perfiles vacío mantiene los valores de producción");
}

static void prueba_directorio_y_ruta() {
    const std::string texto =
        "paquete:\n"
        "  nombre: rutas\n"
        "  version: 1.0.0\n";

    ResultadoManifiesto derivado = analizarManifiesto(texto,
                                                      "proyecto/latino.yaml");
    CHECK(derivado.ok, "el manifiesto con ruta relativa debería ser válido");
    CHECK(fs::path(derivado.manifiesto.directorio) == fs::path("proyecto"),
          "el directorio debería derivarse del padre de la ruta");
    CHECK(derivado.manifiesto.ruta == "proyecto/latino.yaml",
          "la ruta debería conservarse tal cual");

    ResultadoManifiesto explicito =
        analizarManifiesto(texto, "x/latino.yaml", "otro/lugar");
    CHECK(explicito.ok, "el directorio explícito debería ser válido");
    CHECK(explicito.manifiesto.directorio == "otro/lugar",
          "el directorio explícito debería conservarse tal cual");
}

static void prueba_tipo_objetivo() {
    struct Caso {
        const char* tipo;
        bool biblioteca;
        const char* entrada;
    };
    const Caso casos[] = {
        {"binario", false, "fuente/principal.lat"},
        {"bin", false, "fuente/principal.lat"},
        {"biblioteca", true, "fuente/biblioteca.lat"},
        {"lib", true, "fuente/biblioteca.lat"},
    };

    for (const Caso& caso : casos) {
        const std::string texto =
            "paquete:\n"
            "  nombre: tipo\n"
            "  version: 1.0.0\n"
            "objetivo:\n"
            "  tipo: " +
            std::string(caso.tipo) + "\n";
        ResultadoManifiesto resultado = analizarOk(texto, caso.tipo);
        CHECK(resultado.manifiesto.objetivo.biblioteca == caso.biblioteca,
              "tipo de objetivo mal interpretado: " << caso.tipo);
        CHECK(resultado.manifiesto.objetivo.entrada == caso.entrada,
              "entrada predeterminada incorrecta para: " << caso.tipo);
    }

    esperarError("tipo_desconocido",
                 "paquete:\n"
                 "  nombre: tipo\n"
                 "  version: 1.0.0\n"
                 "objetivo:\n"
                 "  tipo: ejecutable\n",
                 "debe ser `binario`/`bin` o `biblioteca`/`lib`", 5);
}

static void prueba_perfiles() {
    ResultadoManifiesto personalizado = analizarOk(
        "paquete:\n"
        "  nombre: perfiles\n"
        "  version: 1.0.0\n"
        "perfiles:\n"
        "  depuracion:\n"
        "    optimizacion: 1\n"
        "    simbolos: falso\n"
        "  produccion:\n"
        "    optimizacion: 3\n"
        "    simbolos: cierto\n",
        "perfiles_personalizados");
    CHECK(personalizado.manifiesto.depuracion.optimizacion == 1,
          "optimización de depuración mal leída");
    CHECK(!personalizado.manifiesto.depuracion.simbolos,
          "símbolos de depuración mal leídos");
    CHECK(personalizado.manifiesto.produccion.optimizacion == 3,
          "optimización de producción mal leída");
    CHECK(personalizado.manifiesto.produccion.simbolos,
          "símbolos de producción mal leídos");

    ResultadoManifiesto parcial = analizarOk(
        "paquete:\n"
        "  nombre: parcial\n"
        "  version: 1.0.0\n"
        "perfiles:\n"
        "  produccion:\n"
        "    optimizacion: 0\n",
        "perfiles_parciales");
    CHECK(parcial.manifiesto.depuracion.optimizacion == 0 &&
              parcial.manifiesto.depuracion.simbolos,
          "depuración conserva sus valores predeterminados");
    CHECK(parcial.manifiesto.produccion.optimizacion == 0,
          "producción toma el valor declarado");
    CHECK(!parcial.manifiesto.produccion.simbolos,
          "producción conserva el valor predeterminado de símbolos");

    ResultadoManifiesto alias = analizarOk(
        "paquete:\n"
        "  nombre: alias\n"
        "  version: 1.0.0\n"
        "perfiles:\n"
        "  depuracion:\n"
        "    simbolos: true\n"
        "  produccion:\n"
        "    simbolos: false\n",
        "perfiles_alias_yaml");
    CHECK(alias.manifiesto.depuracion.simbolos,
          "`true` debería aceptarse como cierto");
    CHECK(!alias.manifiesto.produccion.simbolos,
          "`false` debería aceptarse como falso");

    // Nulo en un campo opcional = no especificado: se usan los predeterminados.
    ResultadoManifiesto nulos = analizarOk(
        "paquete:\n"
        "  nombre: nulos\n"
        "  version: 1.0.0\n"
        "perfiles:\n"
        "  depuracion:\n"
        "    optimizacion: nulo\n"
        "    simbolos: null\n"
        "  produccion:\n"
        "    optimizacion: ~\n"
        "    simbolos: nulo\n",
        "perfiles_nulos");
    CHECK(nulos.manifiesto.depuracion.optimizacion == 0 &&
              nulos.manifiesto.depuracion.simbolos,
          "los nulos de depuración conservan los predeterminados");
    CHECK(nulos.manifiesto.produccion.optimizacion == 2 &&
              !nulos.manifiesto.produccion.simbolos,
          "los nulos de producción conservan los predeterminados");
}

static void prueba_versiones() {
    const char* validas[] = {
        "0.0.0",
        "1.2.3",
        "10.20.30",
        "1.0.0-alpha",
        "1.0.0-alpha.1",
        "1.0.0-x-y.1",
        "1.0.0+build.1",
        "1.0.0-beta+exp.sha.5114f85",
        "1.2.3+01",
    };
    for (const char* version : validas) {
        ResultadoManifiesto resultado =
            analizarOk(manifiestoConVersion(version), version);
        CHECK(resultado.manifiesto.paquete.version == version,
              "versión válida mal conservada: " << version);
    }

    const char* invalidas[] = {
        "",
        "1.2",
        "1.2.3.4",
        "01.2.3",
        "1.02.3",
        "1.2.03",
        "v1.2.3",
        "1.2.3-",
        "1.2.3+",
        "1.2.3-01",
        "1.2.3-beta..1",
        "1.2.3+build..1",
        "1.2.3+a+b",
        "1.2.3-beta!",
        " 1.2.3",
        "~",
        "null",
    };
    for (const char* version : invalidas) {
        esperarError(version, manifiestoConVersion(version), "paquete.version");
    }
}

static void prueba_nombres() {
    const std::string limite64(64, 'a');
    const std::string validos[] = {
        "a", "hola_mundo", "a-b", "abc123", "paquete_1", "con1", limite64,
    };
    for (const std::string& nombre : validos) {
        ResultadoManifiesto resultado =
            analizarOk(manifiestoConNombre(nombre), nombre.c_str());
        CHECK(resultado.manifiesto.paquete.nombre == nombre,
              "nombre válido mal conservado: " << nombre);
    }

    const std::string invalidos[] = {
        "",
        "Hola",
        "1abc",
        "_abc",
        "-abc",
        "hola mundo",
        "hola.mundo",
        "hola/mundo",
        "con",
        "nul",
        "aux",
        "prn",
        "com1",
        "com9",
        "lpt1",
        "lpt9",
        std::string(65, 'a'),
    };
    for (const std::string& nombre : invalidos) {
        esperarError(nombre.c_str(), manifiestoConNombre(nombre),
                     "paquete.nombre");
    }
}

static void prueba_campos_obligatorios() {
    esperarError("sin_paquete",
                 "objetivo:\n"
                 "  tipo: binario\n",
                 "falta la clave obligatoria `paquete`", 1);
    esperarError("paquete_escalar", "paquete: algo\n", "debe ser un mapa", 1);
    esperarError("paquete_vacio", "paquete:\n",
                 "falta la clave obligatoria `paquete.nombre`", 1);
    esperarError("sin_nombre",
                 "paquete:\n"
                 "  version: 1.0.0\n",
                 "falta la clave obligatoria `paquete.nombre`", 1);
    esperarError("sin_version",
                 "paquete:\n"
                 "  nombre: paquete\n",
                 "falta la clave obligatoria `paquete.version`", 1);
    esperarError("nombre_nulo",
                 "paquete:\n"
                 "  nombre: nulo\n"
                 "  version: 1.0.0\n",
                 "no puede estar vacío", 2);
    esperarError("version_nula",
                 "paquete:\n"
                 "  nombre: paquete\n"
                 "  version: null\n",
                 "no puede estar vacío", 3);
    esperarError("nombre_mapa",
                 "paquete:\n"
                 "  nombre:\n"
                 "    x: 1\n"
                 "  version: 1.0.0\n",
                 "debe ser un escalar", 2);
    esperarError("version_secuencia",
                 "paquete:\n"
                 "  nombre: paquete\n"
                 "  version:\n"
                 "    - 1.0.0\n",
                 "debe ser un escalar", 3);
}

static void prueba_claves_desconocidas() {
    esperarError("raiz_desconocida",
                 "paquete:\n"
                 "  nombre: paquete\n"
                 "  version: 1.0.0\n"
                 "desconocida: 1\n",
                 "clave desconocida `desconocida`", 4);
    esperarError("paquete_desconocida",
                 "paquete:\n"
                 "  nombre: paquete\n"
                 "  version: 1.0.0\n"
                 "  autor: Ada\n",
                 "clave desconocida `autor` en `paquete`", 4);
    esperarError("objetivo_desconocida",
                 "paquete:\n"
                 "  nombre: paquete\n"
                 "  version: 1.0.0\n"
                 "objetivo:\n"
                 "  desconocida: 1\n",
                 "clave desconocida `desconocida` en `objetivo`", 5);
    esperarError("perfil_desconocido",
                 "paquete:\n"
                 "  nombre: paquete\n"
                 "  version: 1.0.0\n"
                 "perfiles:\n"
                 "  pruebas:\n"
                 "    optimizacion: 1\n",
                 "clave desconocida `pruebas` en `perfiles`", 5);
    esperarError("campo_de_perfil_desconocido",
                 "paquete:\n"
                 "  nombre: paquete\n"
                 "  version: 1.0.0\n"
                 "perfiles:\n"
                 "  depuracion:\n"
                 "    optimizacion: 1\n"
                 "    extra: 2\n",
                 "clave desconocida `extra` en `perfiles.depuracion`", 7);
}

static void prueba_dependencias() {
    // IA11: `dependencias` locales ahora son válidas con clave `ruta`.
    {
        const ResultadoManifiesto r = analizarManifiesto(
            "paquete:\n"
            "  nombre: app\n"
            "  version: 1.0.0\n"
            "dependencias:\n"
            "  ia:\n"
            "    ruta: ../biblioteca/ia\n");
        CHECK(r.ok, "dependencias_local_valida");
        CHECK(r.manifiesto.dependencias.size() == 1, "dependencias_count");
        if (r.manifiesto.dependencias.size() == 1) {
            CHECK(r.manifiesto.dependencias[0].nombre == "ia",
                  "dependencias_nombre");
            CHECK(r.manifiesto.dependencias[0].ruta == "../biblioteca/ia",
                  "dependencias_ruta");
        }
    }
    // Mapa vacío permitido.
    {
        const ResultadoManifiesto r = analizarManifiesto(
            "paquete:\n"
            "  nombre: paquete\n"
            "  version: 1.0.0\n"
            "dependencias:\n");
        CHECK(r.ok && r.manifiesto.dependencias.empty(), "dependencias_vacia_ok");
    }
    esperarError("dependencias_secuencia",
                 "paquete:\n"
                 "  nombre: paquete\n"
                 "  version: 1.0.0\n"
                 "dependencias: []\n",
                 "debe ser un mapa", 4);
    esperarError("dependencias_remota",
                 "paquete:\n"
                 "  nombre: paquete\n"
                 "  version: 1.0.0\n"
                 "dependencias:\n"
                 "  foo:\n"
                 "    ruta: https://ejemplo.com/foo\n",
                 "no puede ser una URL remota", 6);
    esperarError("dependencias_clave_invalida",
                 "paquete:\n"
                 "  nombre: paquete\n"
                 "  version: 1.0.0\n"
                 "dependencias:\n"
                 "  foo:\n"
                 "    version: 1.0.0\n",
                 "solo soporta dependencias locales con `ruta`", 6);
}

static void prueba_rutas_entrada() {
    const char* validas[] = {
        "fuente/principal.lat",
        "fuente/sub/programa.lat",
        "./fuente/programa.lat",
        "mi_archivo.lat",
    };
    for (const char* entrada : validas) {
        ResultadoManifiesto resultado =
            analizarOk(manifiestoConEntrada(entrada), entrada);
        CHECK(resultado.manifiesto.objetivo.entrada == entrada,
              "entrada válida mal conservada: " << entrada);
    }

    const char* invalidas[] = {
        "/etc/passwd",
        "\\etc\\passwd",
        "C:\\x\\y.lat",
        "C:/x/y.lat",
        "\\\\servidor\\recurso\\x.lat",
        "../fuera.lat",
        "fuente/../fuera.lat",
        "fuente\\..\\fuera.lat",
    };
    for (const char* entrada : invalidas) {
        esperarError(entrada, manifiestoConEntrada(entrada),
                     "ruta relativa sin", 5);
    }

    esperarError("entrada_vacia", manifiestoConEntrada("\"\""),
                 "no puede estar vacío", 5);

    // Nulo = no especificado: se conserva la entrada predeterminada.
    const char* nulas[] = {"nulo", "null", "~"};
    for (const char* valor : nulas) {
        ResultadoManifiesto resultado =
            analizarOk(manifiestoConEntrada(valor), valor);
        CHECK(resultado.manifiesto.objetivo.entrada == "fuente/principal.lat",
              "una entrada nula debería conservar la predeterminada: " << valor);
    }
}

static void prueba_salida() {
    const char* validas[] = {
        "paquete2",
        "MiApp",
        "app-1",
    };
    for (const char* salida : validas) {
        ResultadoManifiesto resultado =
            analizarOk(manifiestoConSalida(salida), salida);
        CHECK(resultado.manifiesto.objetivo.salida == salida,
              "salida válida mal conservada: " << salida);
    }

    esperarError("salida_punto", manifiestoConSalida("hola.exe"),
                 "no puede contener", 5);
    esperarError("salida_barra", manifiestoConSalida("sub/hola"),
                 "no puede contener", 5);
    esperarError("salida_barra_inversa", manifiestoConSalida("sub\\hola"),
                 "no puede contener", 5);
    esperarError("salida_dos_puntos", manifiestoConSalida("hola:1"),
                 "no puede contener `:`", 5);
    esperarError("salida_espacios", manifiestoConSalida("hola mundo"),
                 "espacios", 5);
    esperarError("salida_reservada", manifiestoConSalida("con"),
                 "reservado", 5);
    esperarError("salida_vacia", manifiestoConSalida("\"\""),
                 "no puede estar vacío", 5);
    esperarError("salida_solo_espacios", manifiestoConSalida("\"   \""),
                 "espacios", 5);

    // Nulo = no especificado: se conserva el nombre del paquete.
    const char* nulas[] = {"nulo", "null", "~"};
    for (const char* valor : nulas) {
        ResultadoManifiesto resultado =
            analizarOk(manifiestoConSalida(valor), valor);
        CHECK(resultado.manifiesto.objetivo.salida == "paquete",
              "una salida nula debería usar el nombre del paquete: " << valor);
    }
}

static void prueba_perfiles_invalidos() {
    esperarError("optimizacion_alta",
                 manifiestoConPerfil("  depuracion:\n"
                                     "    optimizacion: 4\n"),
                 "debe estar entre 0 y 3", 6);
    esperarError("optimizacion_negativa",
                 manifiestoConPerfil("  depuracion:\n"
                                     "    optimizacion: -1\n"),
                 "entero entre 0 y 3", 6);
    esperarError("optimizacion_texto",
                 manifiestoConPerfil("  depuracion:\n"
                                     "    optimizacion: dos\n"),
                 "entero entre 0 y 3", 6);
    esperarError("optimizacion_decimal",
                 manifiestoConPerfil("  depuracion:\n"
                                     "    optimizacion: 2.0\n"),
                 "entero entre 0 y 3", 6);
    esperarError("optimizacion_vacia",
                 manifiestoConPerfil("  depuracion:\n"
                                     "    optimizacion:\n"),
                 "entero entre 0 y 3", 6);
    esperarError("simbolos_texto",
                 manifiestoConPerfil("  produccion:\n"
                                     "    simbolos: verdadero\n"),
                 "cierto` o `falso", 6);
    esperarError("simbolos_numero",
                 manifiestoConPerfil("  produccion:\n"
                                     "    simbolos: 1\n"),
                 "cierto` o `falso", 6);
    esperarError("simbolos_vacio",
                 manifiestoConPerfil("  produccion:\n"
                                     "    simbolos:\n"),
                 "cierto` o `falso", 6);
    esperarError("perfiles_escalar",
                 "paquete:\n"
                 "  nombre: paquete\n"
                 "  version: 1.0.0\n"
                 "perfiles: 3\n",
                 "`perfiles` debe ser un mapa", 4);
    esperarError("perfil_escalar",
                 "paquete:\n"
                 "  nombre: paquete\n"
                 "  version: 1.0.0\n"
                 "perfiles:\n"
                 "  depuracion: 1\n",
                 "`perfiles.depuracion` debe ser un mapa", 5);
}

static void prueba_autores() {
    ResultadoManifiesto resultado = analizarOk(
        "paquete:\n"
        "  nombre: autores\n"
        "  version: 1.0.0\n"
        "  autores:\n"
        "    - \"Ada Lovelace <ada@ejemplo.com>\"\n"
        "    - Alan Turing\n",
        "autores");
    CHECK(resultado.manifiesto.paquete.autores.size() == 2,
          "debería haber dos autores");
    if (resultado.manifiesto.paquete.autores.size() == 2) {
        CHECK(resultado.manifiesto.paquete.autores[0] ==
                  "Ada Lovelace <ada@ejemplo.com>",
              "el primer autor mal leído");
        CHECK(resultado.manifiesto.paquete.autores[1] == "Alan Turing",
              "el segundo autor mal leído");
    }

    ResultadoManifiesto vacios = analizarOk(
        "paquete:\n"
        "  nombre: autores\n"
        "  version: 1.0.0\n"
        "  autores: []\n",
        "autores_vacios");
    CHECK(vacios.manifiesto.paquete.autores.empty(),
          "`[]` debería producir una lista vacía");

    ResultadoManifiesto nulos = analizarOk(
        "paquete:\n"
        "  nombre: autores\n"
        "  version: 1.0.0\n"
        "  autores: nulo\n",
        "autores_nulos");
    CHECK(nulos.manifiesto.paquete.autores.empty(),
          "`nulo` debería producir una lista vacía");

    ResultadoManifiesto vacioEscalar = analizarOk(
        "paquete:\n"
        "  nombre: autores\n"
        "  version: 1.0.0\n"
        "  autores:\n",
        "autores_escalar_vacio");
    CHECK(vacioEscalar.manifiesto.paquete.autores.empty(),
          "una clave sin valor debería producir una lista vacía");

    esperarError("autores_escalar",
                 "paquete:\n"
                 "  nombre: autores\n"
                 "  version: 1.0.0\n"
                 "  autores: Ada\n",
                 "debe ser una secuencia", 4);
    esperarError("autores_mapa",
                 "paquete:\n"
                 "  nombre: autores\n"
                 "  version: 1.0.0\n"
                 "  autores:\n"
                 "    -\n"
                 "      nombre: Ada\n",
                 "cada autor debe ser un escalar", 6);
    esperarError("autores_nulo_elemento",
                 "paquete:\n"
                 "  nombre: autores\n"
                 "  version: 1.0.0\n"
                 "  autores:\n"
                 "    - nulo\n",
                 "un autor no puede ser nulo", 5);
}

static void prueba_raiz() {
    esperarError("raiz_escalar", "texto\n", "debe ser un mapa", 1);
    esperarError("raiz_secuencia", "- a\n- b\n", "debe ser un mapa", 1);
    esperarError("documento_vacio", "# solo comentarios\n\n",
                 "documento YAML está vacío", 1);
    esperarError("yaml_tabulacion", "paquete:\n\tnombre: x\n", "tabulaciones",
                 2);
}

static void prueba_formato_error() {
    CHECK(formatearErrorManifiesto(
              ErrorManifiesto{3, 5, "mensaje", "latino.yaml"}) ==
              "latino.yaml:3:5: mensaje",
          "formato con archivo, línea y columna");
    CHECK(formatearErrorManifiesto(
              ErrorManifiesto{0, 0, "mensaje", "latino.yaml"}) ==
              "latino.yaml: mensaje",
          "formato con archivo y sin línea");
    CHECK(formatearErrorManifiesto(ErrorManifiesto{3, 5, "mensaje", ""}) ==
              "3:5: mensaje",
          "formato sin archivo pero con línea");
    CHECK(formatearErrorManifiesto(ErrorManifiesto{0, 0, "mensaje", ""}) ==
              "mensaje",
          "formato mínimo");
}

static void prueba_perfil_de() {
    Manifiesto manifiesto;
    manifiesto.depuracion = PerfilManifiesto{1, true};
    manifiesto.produccion = PerfilManifiesto{3, false};

    const PerfilManifiesto& depuracion =
        perfilDe(manifiesto, Perfil::Depuracion);
    CHECK(depuracion.optimizacion == 1, "perfilDe depuración: optimización");
    CHECK(depuracion.simbolos, "perfilDe depuración: símbolos");

    const PerfilManifiesto& produccion =
        perfilDe(manifiesto, Perfil::Produccion);
    CHECK(produccion.optimizacion == 3, "perfilDe producción: optimización");
    CHECK(!produccion.simbolos, "perfilDe producción: símbolos");
}

// ---------------------------------------------------------------------------
// Archivos reales: carga y descubrimiento
// ---------------------------------------------------------------------------

struct DirectorioTemporal {
    fs::path ruta;

    DirectorioTemporal() {
        const auto sello =
            std::chrono::steady_clock::now().time_since_epoch().count();
        ruta = fs::temp_directory_path() /
               ("latino_test_manifiesto_" + std::to_string(sello));
        std::error_code error;
        fs::remove_all(ruta, error);
        fs::create_directories(ruta, error);
    }

    ~DirectorioTemporal() {
        std::error_code error;
        fs::remove_all(ruta, error);
    }
};

static bool escribirArchivo(const fs::path& ruta, const std::string& contenido) {
    std::ofstream salida(ruta, std::ios::binary);
    salida << contenido;
    return salida.good();
}

static const char* kManifiestoValido =
    "paquete:\n"
    "  nombre: buscado\n"
    "  version: 1.0.0\n";

static void prueba_carga_y_busqueda() {
    DirectorioTemporal temporal;
    CHECK(!temporal.ruta.empty(), "no se pudo preparar el directorio temporal");

    std::error_code error;
    const fs::path proyecto = temporal.ruta / "proyecto";
    const fs::path fuente = proyecto / "fuente";
    const fs::path profundo = fuente / "sub";
    fs::create_directories(profundo, error);
    CHECK(!error, "no se pudo crear el árbol temporal: " << error.message());

    const fs::path manifiesto = proyecto / "latino.yaml";
    CHECK(escribirArchivo(manifiesto, kManifiestoValido),
          "no se pudo escribir latino.yaml");

    // Desde la raíz del proyecto.
    ResultadoBusquedaManifiesto desdeRaiz = buscarManifiesto(proyecto.string());
    CHECK(desdeRaiz.ok, "debería encontrar el manifiesto en la raíz");
    if (desdeRaiz.ok) {
        CHECK(fs::equivalent(desdeRaiz.directorio, proyecto, error),
              "el directorio encontrado debería ser el del proyecto");
        CHECK(fs::equivalent(desdeRaiz.ruta, manifiesto, error),
              "la ruta encontrada debería ser latino.yaml");
    }

    // Desde un subdirectorio.
    ResultadoBusquedaManifiesto desdeSub = buscarManifiesto(profundo.string());
    CHECK(desdeSub.ok, "debería encontrar el manifiesto desde un subdirectorio");
    if (desdeSub.ok) {
        CHECK(fs::equivalent(desdeSub.directorio, proyecto, error),
              "desde un subdirectorio debería subir hasta el proyecto");
    }

    // Desde un archivo: se parte de su directorio.
    const fs::path nota = profundo / "nota.txt";
    CHECK(escribirArchivo(nota, "x"), "no se pudo escribir la nota temporal");
    ResultadoBusquedaManifiesto desdeArchivo = buscarManifiesto(nota.string());
    CHECK(desdeArchivo.ok, "debería encontrar el manifiesto desde un archivo");

    // Cargar el manifiesto encontrado.
    if (desdeRaiz.ok) {
        ResultadoManifiesto cargado = cargarManifiesto(desdeRaiz.ruta);
        CHECK(cargado.ok, "el manifiesto encontrado debería cargarse");
        CHECK(cargado.manifiesto.paquete.nombre == "buscado",
              "el nombre del paquete cargado es incorrecto");
        CHECK(fs::equivalent(cargado.manifiesto.directorio, proyecto, error),
              "el directorio del manifiesto cargado es incorrecto");
        CHECK(fs::equivalent(cargado.manifiesto.ruta, manifiesto, error),
              "la ruta del manifiesto cargado es incorrecta");
    }

    // `latino.yml` como alternativa.
    const fs::path directorioYml = temporal.ruta / "yml";
    fs::create_directories(directorioYml, error);
    CHECK(!error, "no se pudo crear el directorio yml");
    const fs::path manifiestoYml = directorioYml / "latino.yml";
    CHECK(escribirArchivo(manifiestoYml, kManifiestoValido),
          "no se pudo escribir latino.yml");
    ResultadoBusquedaManifiesto desdeYml = buscarManifiesto(directorioYml.string());
    CHECK(desdeYml.ok, "debería aceptarse latino.yml");
    if (desdeYml.ok) {
        CHECK(fs::equivalent(desdeYml.ruta, manifiestoYml, error),
              "la ruta encontrada debería ser latino.yml");
    }

    // Ambos manifiestos en el mismo directorio: ambigüedad.
    const fs::path directorioAmbos = temporal.ruta / "ambos";
    fs::create_directories(directorioAmbos, error);
    CHECK(!error, "no se pudo crear el directorio ambos");
    CHECK(escribirArchivo(directorioAmbos / "latino.yaml", kManifiestoValido),
          "no se pudo escribir el latino.yaml ambiguo");
    CHECK(escribirArchivo(directorioAmbos / "latino.yml", kManifiestoValido),
          "no se pudo escribir el latino.yml ambiguo");
    ResultadoBusquedaManifiesto ambiguo =
        buscarManifiesto(directorioAmbos.string());
    CHECK(!ambiguo.ok, "dos manifiestos en el mismo directorio deberían fallar");
    CHECK(ambiguo.error.mensaje.find("dos manifiestos") != std::string::npos,
          "el error debería mencionar los dos manifiestos");
    CHECK(ambiguo.error.mensaje.find("ambigüedad") != std::string::npos,
          "el error debería explicar la ambigüedad");

    // Sin manifiesto en ningún padre.
    const fs::path sinManifiesto = temporal.ruta / "sin_manifiesto" / "sub";
    fs::create_directories(sinManifiesto, error);
    CHECK(!error, "no se pudo crear el directorio sin manifiesto");
    ResultadoBusquedaManifiesto ninguno =
        buscarManifiesto(sinManifiesto.string());
    CHECK(!ninguno.ok, "sin manifiesto debería devolver un error");
    CHECK(ninguno.error.mensaje.find("no se encontró") != std::string::npos,
          "el error debería indicar que no se encontró el manifiesto");

    // Ruta que no existe.
    const fs::path inexistente = temporal.ruta / "no_existe";
    ResultadoBusquedaManifiesto noExiste =
        buscarManifiesto(inexistente.string());
    CHECK(!noExiste.ok, "una ruta inexistente debería fallar");
    CHECK(noExiste.error.mensaje.find("no es un directorio ni un archivo") !=
              std::string::npos,
          "el error debería describir la ruta inválida");

    // Archivo de manifiesto que no existe.
    const fs::path manifiestoInexistente = temporal.ruta / "no_existe.yaml";
    ResultadoManifiesto faltante =
        cargarManifiesto(manifiestoInexistente.string());
    CHECK(!faltante.ok, "cargar un archivo inexistente debería fallar");
    CHECK(faltante.error.linea == 0 && faltante.error.columna == 0,
          "un error de E/S no debería tener línea ni columna");
    CHECK(faltante.error.mensaje.find("no se pudo abrir") != std::string::npos,
          "el error de E/S debería indicar que no se pudo abrir");
    CHECK(faltante.error.ruta == manifiestoInexistente.string(),
          "el error de E/S debería conservar la ruta");

    // Error de validación en un archivo real: conserva ruta, línea y columna.
    const fs::path directorioMalo = temporal.ruta / "malo";
    fs::create_directories(directorioMalo, error);
    CHECK(!error, "no se pudo crear el directorio malo");
    const fs::path manifiestoMalo = directorioMalo / "latino.yaml";
    CHECK(escribirArchivo(manifiestoMalo,
                          "paquete:\n"
                          "  nombre: malo\n"
                          "  version: 1.0\n"),
          "no se pudo escribir el manifiesto inválido");
    ResultadoManifiesto cargadoMalo = cargarManifiesto(manifiestoMalo.string());
    CHECK(!cargadoMalo.ok, "el manifiesto inválido no debería cargarse");
    CHECK(cargadoMalo.error.linea == 3,
          "el error de validación debería apuntar a la línea 3");
    CHECK(cargadoMalo.error.columna > 0,
          "el error de validación debería indicar una columna");
    CHECK(cargadoMalo.error.ruta == manifiestoMalo.string(),
          "el error de validación debería conservar la ruta del archivo");
    CHECK(formatearErrorManifiesto(cargadoMalo.error).find("latino.yaml:3:") !=
              std::string::npos,
          "el error formateado debería incluir archivo y línea");
}

int main() {
    prueba_manifiesto_completo();
    prueba_predeterminados();
    prueba_directorio_y_ruta();
    prueba_tipo_objetivo();
    prueba_perfiles();
    prueba_versiones();
    prueba_nombres();
    prueba_campos_obligatorios();
    prueba_claves_desconocidas();
    prueba_dependencias();
    prueba_rutas_entrada();
    prueba_salida();
    prueba_perfiles_invalidos();
    prueba_autores();
    prueba_raiz();
    prueba_formato_error();
    prueba_perfil_de();
    prueba_carga_y_busqueda();

    std::cout << "\nComprobaciones: " << g_checks << "   Fallos: " << g_fallos
              << std::endl;
    if (g_fallos == 0) {
        std::cout << "TODAS LAS PRUEBAS DEL MANIFIESTO PASARON." << std::endl;
    }
    return g_fallos == 0 ? 0 : 1;
}
