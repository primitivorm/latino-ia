// yaml_latino.h
//
// Parser del subconjunto estricto de YAML usado por el manifiesto `latino.yaml`
// (ver input/PLAN_MANEJADOR_PAQUETES.md, fase P2).
//
// Subconjunto soportado:
//   - Mapas en bloque con indentación de espacios.
//   - Secuencias en bloque ("- elemento").
//   - Escalares planos, con comillas simples o dobles (escapes básicos).
//   - Comentarios con '#' fuera de comillas.
//   - Líneas en blanco, CRLF/LF y BOM UTF-8.
//   - Colecciones vacías en flujo: "[]" y "{}".
//
// Fuera de alcance (se reporta un error, nunca se interpreta en silencio):
// escalares multilínea ('|' / '>'), anclas/alias ('&' / '*'), etiquetas ('!'),
// documentos múltiples ('---' / '...'), claves complejas ('?'), estilos de
// flujo no vacíos ("[a, b]" / "{a: b}") y tabulaciones para indentar.
//
// El parser es puramente sintáctico: devuelve los escalares como texto y no
// decide si "cierto" es lógico o si "0.1.0" es una versión. Esa validación
// semántica vive en manifiesto.cpp (fase P3).

#ifndef YAML_LATINO_H
#define YAML_LATINO_H

#include <string>
#include <vector>

enum class TipoYaml {
    Escalar,
    Secuencia,
    Mapa,
};

// Nodo del documento YAML. El mismo tipo representa mapas, secuencias y
// escalares. En un mapa, cada hijo es una entrada y su campo `clave` guarda la
// clave; en una secuencia, `clave` queda vacía y los hijos son los elementos.
struct YamlNodo {
    TipoYaml tipo = TipoYaml::Escalar;

    // Clave de la entrada cuando el nodo vive dentro de un mapa.
    std::string clave;

    // Valor del escalar ya sin comillas y con los escapes resueltos.
    std::string escalar;

    // Secuencia: elementos. Mapa: entradas en el orden del documento.
    std::vector<YamlNodo> hijos;

    // Posición del nodo en el documento (1-based).
    int linea = 0;
    int columna = 0;
};

struct ErrorYaml {
    int linea = 0;
    int columna = 0;
    std::string mensaje;
};

struct ResultadoYaml {
    bool ok = false;
    YamlNodo raiz;
    ErrorYaml error;
};

// Analiza `texto` y devuelve el nodo raíz. Si hay un error, `ok` queda en
// false y `error` describe el problema con línea y columna (1-based).
ResultadoYaml analizarYaml(const std::string& texto);

// Devuelve la entrada `clave` de un mapa, o nullptr si no existe o si `mapa`
// no es un mapa.
const YamlNodo* yamlBuscar(const YamlNodo& mapa, const std::string& clave);

// Nombre legible del tipo de nodo, para diagnósticos.
const char* nombreTipoYaml(TipoYaml tipo);

#endif  // YAML_LATINO_H
