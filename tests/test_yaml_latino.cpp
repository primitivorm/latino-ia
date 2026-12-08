// test_yaml_latino.cpp
//
// Pruebas unitarias del parser del subconjunto YAML de `latino.yaml`
// (input/PLAN_MANEJADOR_PAQUETES.md, fase P2).
//
// Cubre mapas, secuencias, escalares con comillas y escapes, comentarios,
// BOM/CRLF, colecciones vacías en flujo y los errores que el parser debe
// rechazar en vez de interpretar en silencio (tabulaciones, duplicados,
// estilos de flujo no vacíos, anclas/alias, documentos múltiples, ...).

#include <iostream>
#include <string>

#include "yaml_latino.h"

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

static YamlNodo analizarOk(const std::string& texto) {
    ResultadoYaml resultado = analizarYaml(texto);
    ++g_checks;
    if (!resultado.ok) {
        ++g_fallos;
        std::cerr << "  FALLO: se esperaba un documento valido, pero fallo en "
                  << "linea " << resultado.error.linea << ", columna "
                  << resultado.error.columna << ": " << resultado.error.mensaje
                  << "\n--- documento ---\n"
                  << texto << "\n";
    }
    return resultado.raiz;
}

static void esperarError(const char* nombre, const std::string& texto,
                         const std::string& fragmento, int lineaEsperada = 0) {
    ResultadoYaml resultado = analizarYaml(texto);
    ++g_checks;
    if (resultado.ok) {
        ++g_fallos;
        std::cerr << "  FALLO [" << nombre << "]: se esperaba un error, pero el "
                  << "documento fue aceptado\n--- documento ---\n"
                  << texto << "\n";
        return;
    }

    ++g_checks;
    if (resultado.error.mensaje.find(fragmento) == std::string::npos) {
        ++g_fallos;
        std::cerr << "  FALLO [" << nombre << "]: el mensaje '" << resultado.error.mensaje
                  << "' no contiene '" << fragmento << "'\n";
    }

    if (lineaEsperada != 0) {
        ++g_checks;
        if (resultado.error.linea != lineaEsperada) {
            ++g_fallos;
            std::cerr << "  FALLO [" << nombre << "]: se esperaba el error en la linea "
                      << lineaEsperada << ", pero fue en la linea "
                      << resultado.error.linea << "\n";
        }
    }

    ++g_checks;
    if (resultado.error.columna <= 0) {
        ++g_fallos;
        std::cerr << "  FALLO [" << nombre << "]: la columna reportada no es positiva\n";
    }
}

static const YamlNodo* buscar(const YamlNodo& nodo, const std::string& clave) {
    const YamlNodo* hijo = yamlBuscar(nodo, clave);
    ++g_checks;
    if (hijo == nullptr) {
        ++g_fallos;
        std::cerr << "  FALLO: falta la clave '" << clave << "'\n";
    }
    return hijo;
}

static std::string escalarDe(const YamlNodo& nodo, const std::string& clave) {
    const YamlNodo* hijo = buscar(nodo, clave);
    if (hijo == nullptr) return "<falta>";
    ++g_checks;
    if (hijo->tipo != TipoYaml::Escalar) {
        ++g_fallos;
        std::cerr << "  FALLO: '" << clave << "' deberia ser escalar, es "
                  << nombreTipoYaml(hijo->tipo) << "\n";
    }
    return hijo->escalar;
}

static void prueba_mapa_simple() {
    std::string texto =
        "nombre: hola_mundo\n"
        "version: 0.1.0\n"
        "activo: cierto\n"
        "vacio:\n";

    YamlNodo raiz = analizarOk(texto);
    CHECK(raiz.tipo == TipoYaml::Mapa, "la raiz deberia ser un mapa");
    CHECK(raiz.hijos.size() == 4, "el mapa deberia tener 4 entradas");
    CHECK(raiz.linea == 1 && raiz.columna == 1, "la raiz empieza en linea 1, columna 1");

    CHECK(escalarDe(raiz, "nombre") == "hola_mundo", "nombre mal leido");
    CHECK(escalarDe(raiz, "version") == "0.1.0",
          "el parser no debe interpretar la version");
    CHECK(escalarDe(raiz, "activo") == "cierto",
          "el parser no debe interpretar el logico");

    const YamlNodo* vacio = buscar(raiz, "vacio");
    if (vacio != nullptr) {
        CHECK(vacio->tipo == TipoYaml::Escalar, "una clave sin valor es un escalar");
        CHECK(vacio->escalar.empty(), "una clave sin valor es un escalar vacio");
        CHECK(vacio->linea == 4 && vacio->columna == 1,
              "la entrada 'vacio' deberia ubicarse en linea 4, columna 1");
    }

    // Orden de documento preservado.
    CHECK(raiz.hijos.size() == 4 && raiz.hijos[0].clave == "nombre" &&
              raiz.hijos[3].clave == "vacio",
          "las entradas deben conservar el orden del documento");

    CHECK(yamlBuscar(raiz, "inexistente") == nullptr,
          "yamlBuscar debe devolver nullptr para una clave ausente");
}

static void prueba_mapas_anidados() {
    std::string texto =
        "paquete:\n"
        "  nombre: utilidades\n"
        "  version: 1.2.3\n"
        "objetivo:\n"
        "  tipo: biblioteca\n";

    YamlNodo raiz = analizarOk(texto);
    const YamlNodo* paquete = buscar(raiz, "paquete");
    if (paquete == nullptr) return;

    CHECK(paquete->tipo == TipoYaml::Mapa, "paquete deberia ser un mapa");
    CHECK(paquete->hijos.size() == 2, "paquete deberia tener 2 entradas");
    CHECK(escalarDe(*paquete, "nombre") == "utilidades", "nombre anidado mal leido");
    CHECK(escalarDe(*paquete, "version") == "1.2.3", "version anidada mal leida");

    const YamlNodo* nombre = buscar(*paquete, "nombre");
    if (nombre != nullptr) {
        CHECK(nombre->linea == 2 && nombre->columna == 3,
              "la clave 'nombre' deberia ubicarse en linea 2, columna 3");
    }

    const YamlNodo* objetivo = buscar(raiz, "objetivo");
    if (objetivo != nullptr) {
        CHECK(objetivo->tipo == TipoYaml::Mapa, "objetivo deberia ser un mapa");
        CHECK(escalarDe(*objetivo, "tipo") == "biblioteca", "tipo mal leido");
    }
}

static void prueba_secuencias() {
    std::string texto =
        "autores:\n"
        "  - \"Ada Lovelace <ada@ejemplo.com>\"\n"
        "  - Alan Turing\n"
        "  - 42\n"
        "vacia: []\n"
        "nulos:\n"
        "  -\n"
        "  - dos\n";

    YamlNodo raiz = analizarOk(texto);

    const YamlNodo* autores = buscar(raiz, "autores");
    if (autores != nullptr) {
        CHECK(autores->tipo == TipoYaml::Secuencia, "autores deberia ser una secuencia");
        CHECK(autores->hijos.size() == 3, "autores deberia tener 3 elementos");
        if (autores->hijos.size() == 3) {
            CHECK(autores->hijos[0].escalar == "Ada Lovelace <ada@ejemplo.com>",
                  "el primer autor deberia perder las comillas");
            CHECK(autores->hijos[1].escalar == "Alan Turing", "el segundo autor mal leido");
            CHECK(autores->hijos[2].escalar == "42",
                  "los numeros se devuelven como texto");
        }
    }

    const YamlNodo* vacia = buscar(raiz, "vacia");
    if (vacia != nullptr) {
        CHECK(vacia->tipo == TipoYaml::Secuencia, "'[]' es una secuencia vacia");
        CHECK(vacia->hijos.empty(), "'[]' no deberia tener elementos");
    }

    const YamlNodo* nulos = buscar(raiz, "nulos");
    if (nulos != nullptr) {
        CHECK(nulos->hijos.size() == 2, "nulos deberia tener 2 elementos");
        if (nulos->hijos.size() == 2) {
            CHECK(nulos->hijos[0].tipo == TipoYaml::Escalar &&
                      nulos->hijos[0].escalar.empty(),
                  "'-' sin valor es un escalar vacio");
            CHECK(nulos->hijos[1].escalar == "dos", "el segundo elemento de nulos mal leido");
        }
    }
}

static void prueba_secuencia_de_mapas() {
    std::string texto =
        "items:\n"
        "  -\n"
        "    nombre: uno\n"
        "    valor: 1\n"
        "  -\n"
        "    nombre: dos\n";

    YamlNodo raiz = analizarOk(texto);
    const YamlNodo* items = buscar(raiz, "items");
    if (items == nullptr) return;

    CHECK(items->tipo == TipoYaml::Secuencia, "items deberia ser una secuencia");
    CHECK(items->hijos.size() == 2, "items deberia tener 2 elementos");
    if (items->hijos.size() != 2) return;

    CHECK(items->hijos[0].tipo == TipoYaml::Mapa, "el primer elemento deberia ser un mapa");
    CHECK(items->hijos[1].tipo == TipoYaml::Mapa, "el segundo elemento deberia ser un mapa");
    CHECK(escalarDe(items->hijos[0], "nombre") == "uno", "nombre del primer elemento mal leido");
    CHECK(escalarDe(items->hijos[1], "nombre") == "dos", "nombre del segundo elemento mal leido");
}

static void prueba_comentarios() {
    std::string texto =
        "# comentario completo\n"
        "paquete:\n"
        "  nombre: hola   # comentario en linea\n"
        "  descripcion: \"a # b\"   # el # de adentro de comillas se conserva\n"
        "  literal: 'x # y'\n"
        "  apostrofo: O'Brien  # no abre una comilla\n"
        "  # comentario indentado\n"
        "\n"
        "objetivo: {}\n";

    YamlNodo raiz = analizarOk(texto);
    const YamlNodo* paquete = buscar(raiz, "paquete");
    if (paquete == nullptr) return;

    CHECK(escalarDe(*paquete, "nombre") == "hola",
          "el comentario de linea no debe formar parte del valor");
    CHECK(escalarDe(*paquete, "descripcion") == "a # b",
          "el '#' entre comillas dobles se conserva");
    CHECK(escalarDe(*paquete, "literal") == "x # y",
          "el '#' entre comillas simples se conserva");
    CHECK(escalarDe(*paquete, "apostrofo") == "O'Brien",
          "un apostrofo dentro de un escalar plano no abre una comilla");

    const YamlNodo* objetivo = buscar(raiz, "objetivo");
    if (objetivo != nullptr) {
        CHECK(objetivo->tipo == TipoYaml::Mapa, "'{}' es un mapa vacio");
        CHECK(objetivo->hijos.empty(), "'{}' no deberia tener entradas");
    }
}

static void prueba_comillas_y_escapes() {
    std::string texto =
        "simple: 'sin \\n escapes'\n"
        "apostrofo: 'it''s'\n"
        "doble: \"linea1\\nlinea2\"\n"
        "tab: \"a\\tb\"\n"
        "comilla: \"dice \\\"hola\\\"\"\n"
        "barra: \"c:\\\\ruta\"\n";

    YamlNodo raiz = analizarOk(texto);
    CHECK(escalarDe(raiz, "simple") == "sin \\n escapes",
          "las comillas simples no interpretan escapes");
    CHECK(escalarDe(raiz, "apostrofo") == "it's",
          "'' dentro de comillas simples representa una comilla");
    CHECK(escalarDe(raiz, "doble") == "linea1\nlinea2",
          "\\n en comillas dobles debe ser un salto de linea");
    CHECK(escalarDe(raiz, "tab") == "a\tb",
          "\\t en comillas dobles debe ser una tabulacion");
    CHECK(escalarDe(raiz, "comilla") == "dice \"hola\"",
          "\\\" en comillas dobles debe ser una comilla");
    CHECK(escalarDe(raiz, "barra") == "c:\\ruta",
          "\\\\ en comillas dobles debe ser una barra invertida");
}

static void prueba_bom_y_crlf() {
    std::string texto =
        "\xEF\xBB\xBFpaquete:\r\n"
        "  nombre: hola\r\n"
        "  version: 0.1.0\r\n"
        "  autores:\r\n"
        "    - uno\r\n";

    YamlNodo raiz = analizarOk(texto);

    const YamlNodo* paquete = buscar(raiz, "paquete");
    if (paquete == nullptr) return;
    CHECK(escalarDe(*paquete, "nombre") == "hola",
          "el BOM no debe pegarse a la primera clave");
    CHECK(escalarDe(*paquete, "version") == "0.1.0",
          "CRLF no debe dejar un '\\r' al final del valor");

    const YamlNodo* autores = buscar(*paquete, "autores");
    if (autores != nullptr) {
        CHECK(autores->tipo == TipoYaml::Secuencia && autores->hijos.size() == 1,
              "la secuencia con CRLF deberia tener un elemento");
    }
}

static void prueba_nulos_como_texto() {
    std::string texto =
        "a: ~\n"
        "b: null\n"
        "c: nulo\n"
        "d:\n";

    YamlNodo raiz = analizarOk(texto);
    CHECK(escalarDe(raiz, "a") == "~", "el parser no interpreta '~'");
    CHECK(escalarDe(raiz, "b") == "null", "el parser no interpreta 'null'");
    CHECK(escalarDe(raiz, "c") == "nulo", "el parser no interpreta 'nulo'");
    CHECK(escalarDe(raiz, "d").empty(), "una clave sin valor es un escalar vacio");
}

static void prueba_escalar_raiz() {
    YamlNodo raiz = analizarOk("solo texto\n");
    CHECK(raiz.tipo == TipoYaml::Escalar, "un documento escalar deberia ser escalar");
    CHECK(raiz.escalar == "solo texto", "el escalar raiz mal leido");
}

static void prueba_errores_de_indentacion() {
    esperarError("tabulacion", "paquete:\n\tnombre: x\n", "tabulaciones", 2);
    esperarError("mezcla_mapa_secuencia", "clave: a\n- b\n",
                 "no se puede mezclar", 2);
    esperarError("mezcla_secuencia_mapa", "- a\nclave: b\n",
                 "no se pueden mezclar", 2);
    esperarError("indentacion_inesperada", "a:\n  b: 1\n c: 2\n",
                 "indentación inesperada", 3);
    esperarError("hijos_de_escalar", "a: 1\n  b: 2\n",
                 "no puede tener hijos", 2);
    esperarError("escalar_raiz_con_hijos", "hola\n  mundo\n",
                 "indentación inesperada", 2);
}

static void prueba_errores_de_comillas() {
    esperarError("comilla_doble_sin_cerrar", "a: \"sin cerrar\n",
                 "comilla doble sin cerrar", 1);
    esperarError("comilla_simple_sin_cerrar", "a: 'sin cerrar\n",
                 "comilla simple sin cerrar", 1);
    esperarError("escape_desconocido", "a: \"x\\q\"\n",
                 "escape no soportado", 1);
    esperarError("escape_incompleto", "a: \"x\\\n", "escape incompleto", 1);
    esperarError("texto_tras_cierre", "a: \"x\" sobra\n",
                 "texto inesperado", 1);
}

static void prueba_errores_fuera_de_subconjunto() {
    esperarError("flujo_secuencia", "a: [1, 2]\n",
                 "estilos de flujo", 1);
    esperarError("flujo_mapa", "a: {b: c}\n",
                 "estilos de flujo", 1);
    esperarError("multilinea_pipe", "a: |\n  texto\n",
                 "multilínea", 1);
    esperarError("multilinea_fold", "a: >\n  texto\n",
                 "multilínea", 1);
    esperarError("ancla", "a: &ref 1\n", "anclas", 1);
    esperarError("alias", "a: *ref\n", "alias", 1);
    esperarError("etiqueta", "a: !tag 1\n", "etiquetas", 1);
    esperarError("documento_multiple", "---\na: 1\n",
                 "documentos múltiples", 1);
    esperarError("fin_de_documento", "...\n", "documentos múltiples", 1);
    esperarError("directiva", "%YAML 1.2\n", "directivas", 1);
    esperarError("clave_compleja", "? clave\n", "claves complejas", 1);
    esperarError("clave_compleja_en_mapa", "a: 1\n? b: c\n",
                 "construcción no soportada", 2);
    esperarError("clave_anclada", "&x clave: valor\n",
                 "construcción no soportada", 1);
    esperarError("mapa_en_linea", "a: b: c\n", "mapas en línea", 1);
    esperarError("mapa_en_secuencia", "- a: b\n",
                 "mapas dentro de elementos de secuencia", 1);
    esperarError("elemento_en_linea_de_valor", "a: - b\n",
                 "deben ir en su propia línea", 1);
}

static void prueba_errores_de_estructura() {
    esperarError("documento_vacio", "# solo comentarios\n\n",
                 "documento YAML está vacío", 1);
    esperarError("clave_vacia", ": valor\n", "no puede estar vacía", 1);
    esperarError("clave_duplicada", "paquete:\n  nombre: a\n  nombre: b\n",
                 "clave duplicada", 3);
    esperarError("clave_duplicada_con_comillas", "\"a\": 1\na: 2\n",
                 "clave duplicada", 2);
    esperarError("clave_duplicada_anidada", "a:\n  x: 1\n  x: 2\n",
                 "clave duplicada", 3);
}

static void prueba_profundidad_maxima() {
    std::string permitido;
    for (int nivel = 0; nivel < 32; ++nivel) {
        permitido += std::string(static_cast<std::size_t>(nivel) * 2, ' ');
        permitido += "n" + std::to_string(nivel) + ":\n";
    }
    YamlNodo raiz = analizarOk(permitido);
    CHECK(raiz.tipo == TipoYaml::Mapa, "32 niveles de anidamiento deberian ser validos");

    std::string excedido;
    for (int nivel = 0; nivel < 34; ++nivel) {
        excedido += std::string(static_cast<std::size_t>(nivel) * 2, ' ');
        excedido += "n" + std::to_string(nivel) + ":\n";
    }
    esperarError("profundidad", excedido, "profundidad máxima", 34);
}

static void prueba_manifiesto_completo() {
    // Ejemplo completo de la sección "Manifiesto latino.yaml" del plan.
    std::string texto =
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

    YamlNodo raiz = analizarOk(texto);
    const YamlNodo* paquete = buscar(raiz, "paquete");
    const YamlNodo* objetivo = buscar(raiz, "objetivo");
    const YamlNodo* perfiles = buscar(raiz, "perfiles");
    if (paquete == nullptr || objetivo == nullptr || perfiles == nullptr) return;

    CHECK(escalarDe(*paquete, "nombre") == "hola_mundo", "nombre mal leido");
    CHECK(escalarDe(*paquete, "descripcion") == "Mi primer programa en Latino",
          "descripcion mal leida");

    const YamlNodo* autores = buscar(*paquete, "autores");
    if (autores != nullptr) {
        CHECK(autores->tipo == TipoYaml::Secuencia && autores->hijos.size() == 1,
              "autores deberia ser una secuencia de un elemento");
    }

    CHECK(escalarDe(*objetivo, "tipo") == "binario", "tipo de objetivo mal leido");
    CHECK(escalarDe(*objetivo, "entrada") == "fuente/principal.lat",
          "entrada mal leida");

    const YamlNodo* depuracion = buscar(*perfiles, "depuracion");
    const YamlNodo* produccion = buscar(*perfiles, "produccion");
    if (depuracion != nullptr) {
        CHECK(escalarDe(*depuracion, "optimizacion") == "0",
              "optimizacion de depuracion mal leida");
        CHECK(escalarDe(*depuracion, "simbolos") == "cierto",
              "simbolos de depuracion mal leido");
    }
    if (produccion != nullptr) {
        CHECK(escalarDe(*produccion, "optimizacion") == "2",
              "optimizacion de produccion mal leida");
        CHECK(escalarDe(*produccion, "simbolos") == "falso",
              "simbolos de produccion mal leido");
    }
}

static void prueba_yamlBuscar_no_mapa() {
    YamlNodo secuencia = analizarOk("- a\n- b\n");
    CHECK(secuencia.tipo == TipoYaml::Secuencia, "la raiz deberia ser una secuencia");
    CHECK(yamlBuscar(secuencia, "a") == nullptr,
          "yamlBuscar sobre una secuencia devuelve nullptr");

    YamlNodo escalar = analizarOk("texto\n");
    CHECK(yamlBuscar(escalar, "texto") == nullptr,
          "yamlBuscar sobre un escalar devuelve nullptr");
}

int main() {
    prueba_mapa_simple();
    prueba_mapas_anidados();
    prueba_secuencias();
    prueba_secuencia_de_mapas();
    prueba_comentarios();
    prueba_comillas_y_escapes();
    prueba_bom_y_crlf();
    prueba_nulos_como_texto();
    prueba_escalar_raiz();
    prueba_manifiesto_completo();

    prueba_errores_de_indentacion();
    prueba_errores_de_comillas();
    prueba_errores_fuera_de_subconjunto();
    prueba_errores_de_estructura();
    prueba_profundidad_maxima();

    prueba_yamlBuscar_no_mapa();

    std::cout << "\nComprobaciones: " << g_checks << "   Fallos: " << g_fallos
              << std::endl;
    if (g_fallos == 0)
        std::cout << "TODAS LAS PRUEBAS DEL PARSER YAML PASARON." << std::endl;
    return g_fallos == 0 ? 0 : 1;
}
