// yaml_latino.cpp — ver yaml_latino.h

#include "yaml_latino.h"

#include <cstddef>

namespace {

// Límite de anidamiento del documento (fase P2 del plan).
constexpr int kProfundidadMaxima = 32;

// Error interno del parser. Se convierte en ErrorYaml en analizarYaml().
struct Fallo {
    int linea;
    int columna;
    std::string mensaje;
};

// Línea significativa (sin comentario ni espacios sobrantes).
struct Linea {
    int indent = 0;        // cantidad de espacios iniciales
    std::string texto;     // contenido, sin comentario ni espacios finales
    int numero = 1;        // línea 1-based en el documento
    int columna = 1;       // columna 1-based del primer carácter de `texto`
};

bool esEspacio(char c) {
    return c == ' ' || c == '\t';
}

std::string recortarDerecha(const std::string& texto) {
    std::size_t fin = texto.size();
    while (fin > 0 && esEspacio(texto[fin - 1])) --fin;
    return texto.substr(0, fin);
}

// Una comilla solo abre un escalar entre comillas cuando está al comienzo de
// un token (así `O'Brien` es un escalar plano, no una comilla abierta).
bool iniciaComilla(const std::string& texto, std::size_t p) {
    if (p == 0) return true;
    char anterior = texto[p - 1];
    return anterior == ' ' || anterior == '\t' || anterior == ':' ||
           anterior == '-' || anterior == '[' || anterior == '{' ||
           anterior == ',';
}

// Busca el ':' que separa una clave de su valor en un mapa en bloque. Solo
// cuenta un ':' fuera de comillas seguido de espacio o fin de línea.
std::size_t buscarDosPuntos(const std::string& texto) {
    char comilla = 0;
    for (std::size_t p = 0; p < texto.size(); ++p) {
        char c = texto[p];
        if (comilla != 0) {
            if (comilla == '"' && c == '\\') {
                ++p;
                continue;
            }
            if (c == comilla) {
                if (comilla == '\'' && p + 1 < texto.size() && texto[p + 1] == '\'') {
                    ++p;
                    continue;
                }
                comilla = 0;
            }
            continue;
        }
        if ((c == '\'' || c == '"') && iniciaComilla(texto, p)) {
            comilla = c;
            continue;
        }
        if (c == ':' && (p + 1 == texto.size() || texto[p + 1] == ' ')) return p;
    }
    return std::string::npos;
}

// Convierte el texto crudo en líneas significativas, validando tabulaciones
// de indentación y eliminando comentarios y líneas en blanco.
std::vector<Linea> prepararLineas(const std::string& texto) {
    std::vector<Linea> lineas;
    std::size_t inicio = 0;

    // BOM UTF-8 al comienzo del archivo.
    if (texto.size() >= 3 &&
        static_cast<unsigned char>(texto[0]) == 0xEF &&
        static_cast<unsigned char>(texto[1]) == 0xBB &&
        static_cast<unsigned char>(texto[2]) == 0xBF) {
        inicio = 3;
    }

    int numero = 1;
    while (inicio <= texto.size()) {
        std::size_t fin = texto.find('\n', inicio);
        if (fin == std::string::npos) fin = texto.size();

        std::string cruda = texto.substr(inicio, fin - inicio);
        if (!cruda.empty() && cruda.back() == '\r') cruda.pop_back();

        // Indentación: solo espacios; una tabulación aquí es un error.
        std::size_t contenido = 0;
        while (contenido < cruda.size() && esEspacio(cruda[contenido])) {
            if (cruda[contenido] == '\t') {
                throw Fallo{numero, static_cast<int>(contenido) + 1,
                            "las tabulaciones no se permiten para indentar; usa espacios"};
            }
            ++contenido;
        }

        // Comentario: '#' fuera de comillas.
        std::size_t comentario = cruda.size();
        char comilla = 0;
        for (std::size_t p = contenido; p < cruda.size(); ++p) {
            char c = cruda[p];
            if (comilla != 0) {
                if (comilla == '"' && c == '\\') {
                    ++p;
                    continue;
                }
                if (c == comilla) {
                    if (comilla == '\'' && p + 1 < cruda.size() && cruda[p + 1] == '\'') {
                        ++p;
                        continue;
                    }
                    comilla = 0;
                }
                continue;
            }
            if ((c == '\'' || c == '"') && iniciaComilla(cruda, p)) {
                comilla = c;
                continue;
            }
            if (c == '#') {
                comentario = p;
                break;
            }
        }

        std::string significativa =
            recortarDerecha(cruda.substr(contenido, comentario - contenido));

        // Las líneas en blanco (o solo comentario) no entran en la lista.
        if (!significativa.empty()) {
            Linea linea;
            linea.indent = static_cast<int>(contenido);
            linea.texto = significativa;
            linea.numero = numero;
            linea.columna = static_cast<int>(contenido) + 1;
            lineas.push_back(linea);
        }

        if (fin == texto.size()) break;
        inicio = fin + 1;
        ++numero;
    }

    return lineas;
}

bool esItemSecuencia(const std::string& texto) {
    return !texto.empty() && texto[0] == '-' &&
           (texto.size() == 1 || texto[1] == ' ');
}

class Parser {
public:
    explicit Parser(const std::string& texto) : lineas_(prepararLineas(texto)) {}

    YamlNodo analizar() {
        if (lineas_.empty()) {
            throw Fallo{1, 1, "el documento YAML está vacío"};
        }
        std::size_t i = 0;
        YamlNodo raiz = analizarBloque(i, lineas_[0].indent, 0);
        if (i < lineas_.size()) {
            throw Fallo{lineas_[i].numero, lineas_[i].columna,
                        "indentación inesperada"};
        }
        return raiz;
    }

private:
    std::vector<Linea> lineas_;

    static Fallo error(const Linea& linea, const std::string& mensaje) {
        return Fallo{linea.numero, linea.columna, mensaje};
    }

    static Fallo errorEn(const Linea& linea, std::size_t offset,
                         const std::string& mensaje) {
        return Fallo{linea.numero, linea.columna + static_cast<int>(offset),
                     mensaje};
    }

    YamlNodo analizarBloque(std::size_t& i, int indent, int profundidad) {
        if (profundidad > kProfundidadMaxima) {
            throw Fallo{lineas_[i].numero, lineas_[i].columna,
                        "profundidad máxima de anidamiento (32) excedida"};
        }

        const Linea& linea = lineas_[i];
        if (linea.texto[0] == '?' &&
            (linea.texto.size() == 1 || linea.texto[1] == ' ')) {
            throw error(linea, "las claves complejas ('?') no están soportadas");
        }
        if (esItemSecuencia(linea.texto)) {
            return analizarSecuencia(i, indent, profundidad);
        }
        if (buscarDosPuntos(linea.texto) != std::string::npos) {
            return analizarMapa(i, indent, profundidad);
        }

        // Escalar en una sola línea (solo puede quedar como raíz o como valor
        // de una entrada cuya clave ya se procesó).
        YamlNodo nodo =
            analizarValorEnLinea(linea.texto, linea.numero, linea.columna,
                                 profundidad);
        ++i;
        return nodo;
    }

    YamlNodo analizarMapa(std::size_t& i, int indent, int profundidad) {
        YamlNodo mapa;
        mapa.tipo = TipoYaml::Mapa;
        mapa.linea = lineas_[i].numero;
        mapa.columna = lineas_[i].columna;

        while (i < lineas_.size()) {
            const Linea linea = lineas_[i];
            if (linea.indent < indent) break;
            if (linea.indent > indent) throw error(linea, "indentación inesperada");
            if (esItemSecuencia(linea.texto)) {
                throw error(linea,
                            "no se puede mezclar una secuencia con un mapa en el mismo nivel");
            }

            std::size_t dosPuntos = buscarDosPuntos(linea.texto);
            if (dosPuntos == std::string::npos) {
                throw error(linea, "se esperaba 'clave: valor'");
            }

            std::string claveCruda =
                recortarDerecha(linea.texto.substr(0, dosPuntos));
            if (claveCruda.empty()) {
                throw error(linea, "la clave de un mapa no puede estar vacía");
            }
            // Una clave plana no puede comenzar con un indicador reservado de
            // YAML (ancla, alias, etiqueta, flujo, ...): fuera del subconjunto.
            const char inicioClave = claveCruda[0];
            if (inicioClave == '&' || inicioClave == '*' || inicioClave == '!' ||
                inicioClave == '%' || inicioClave == '|' || inicioClave == '>' ||
                inicioClave == '@' || inicioClave == '`' || inicioClave == '[' ||
                inicioClave == '{' ||
                (inicioClave == '?' &&
                 (claveCruda.size() == 1 || claveCruda[1] == ' '))) {
                throw error(linea,
                            "la clave del mapa usa una construcción no soportada");
            }
            std::string clave =
                analizarEscalar(claveCruda, linea.numero, linea.columna);

            for (const YamlNodo& previa : mapa.hijos) {
                if (previa.clave == clave) {
                    throw Fallo{linea.numero, linea.columna,
                                "clave duplicada '" + clave +
                                    "' (ya definida en la línea " +
                                    std::to_string(previa.linea) + ")"};
                }
            }

            std::string restoCrudo = linea.texto.substr(dosPuntos + 1);
            std::size_t espacios = 0;
            while (espacios < restoCrudo.size() && restoCrudo[espacios] == ' ') {
                ++espacios;
            }
            std::string resto = recortarDerecha(restoCrudo.substr(espacios));
            int columnaResto = linea.columna +
                               static_cast<int>(dosPuntos + 1 + espacios);

            const int numeroLinea = linea.numero;
            const int columnaClave = linea.columna;
            ++i;

            YamlNodo entrada;
            if (resto.empty()) {
                if (i < lineas_.size() && lineas_[i].indent > indent) {
                    entrada =
                        analizarBloque(i, lineas_[i].indent, profundidad + 1);
                } else {
                    // "clave:" sin valor es un escalar vacío (nulo).
                    entrada.tipo = TipoYaml::Escalar;
                    entrada.escalar.clear();
                }
            } else {
                entrada = analizarValorEnLinea(resto, numeroLinea, columnaResto,
                                               profundidad + 1);
                if (i < lineas_.size() && lineas_[i].indent > indent) {
                    throw error(lineas_[i],
                                "una entrada con valor en la misma línea no puede tener hijos");
                }
            }

            entrada.clave = clave;
            entrada.linea = numeroLinea;
            entrada.columna = columnaClave;
            mapa.hijos.push_back(std::move(entrada));
        }

        return mapa;
    }

    YamlNodo analizarSecuencia(std::size_t& i, int indent, int profundidad) {
        YamlNodo secuencia;
        secuencia.tipo = TipoYaml::Secuencia;
        secuencia.linea = lineas_[i].numero;
        secuencia.columna = lineas_[i].columna;

        while (i < lineas_.size()) {
            const Linea linea = lineas_[i];
            if (linea.indent < indent) break;
            if (linea.indent > indent) throw error(linea, "indentación inesperada");
            if (!esItemSecuencia(linea.texto)) {
                throw error(linea,
                            "se esperaba un elemento '- ' o una clave de mapa; no se pueden mezclar en el mismo nivel");
            }

            std::string restoCrudo = linea.texto.substr(1);
            std::size_t espacios = 0;
            while (espacios < restoCrudo.size() && restoCrudo[espacios] == ' ') {
                ++espacios;
            }
            std::string resto = recortarDerecha(restoCrudo.substr(espacios));
            int columnaResto =
                linea.columna + 1 + static_cast<int>(espacios);

            const int numeroLinea = linea.numero;
            ++i;

            YamlNodo hijo;
            if (resto.empty()) {
                if (i < lineas_.size() && lineas_[i].indent > indent) {
                    hijo = analizarBloque(i, lineas_[i].indent, profundidad + 1);
                } else {
                    hijo.tipo = TipoYaml::Escalar;
                    hijo.escalar.clear();
                }
            } else {
                if (buscarDosPuntos(resto) != std::string::npos) {
                    throw errorEn(linea, 1 + espacios,
                                  "los mapas dentro de elementos de secuencia no están soportados en v1; usa un bloque indentado");
                }
                hijo = analizarValorEnLinea(resto, numeroLinea, columnaResto,
                                            profundidad + 1);
                if (i < lineas_.size() && lineas_[i].indent > indent) {
                    throw error(lineas_[i],
                                "una entrada con valor en la misma línea no puede tener hijos");
                }
            }
            secuencia.hijos.push_back(std::move(hijo));
        }

        return secuencia;
    }

    YamlNodo analizarValorEnLinea(const std::string& texto, int linea,
                                  int columna, int profundidad) {
        if (profundidad > kProfundidadMaxima) {
            throw Fallo{linea, columna,
                        "profundidad máxima de anidamiento (32) excedida"};
        }

        YamlNodo nodo;
        nodo.linea = linea;
        nodo.columna = columna;

        if (texto == "[]") {
            nodo.tipo = TipoYaml::Secuencia;
            return nodo;
        }
        if (texto == "{}") {
            nodo.tipo = TipoYaml::Mapa;
            return nodo;
        }

        const char primero = texto[0];
        if (primero == '[' || primero == '{') {
            throw Fallo{linea, columna,
                        "los estilos de flujo no vacíos ('[...]' / '{...}') no están soportados"};
        }
        if (primero == '|' || primero == '>') {
            throw Fallo{linea, columna,
                        "los escalares multilínea ('|' / '>') no están soportados"};
        }
        if (primero == '&') {
            throw Fallo{linea, columna, "las anclas ('&') no están soportadas"};
        }
        if (primero == '*') {
            throw Fallo{linea, columna, "los alias ('*') no están soportados"};
        }
        if (primero == '!') {
            throw Fallo{linea, columna, "las etiquetas ('!') no están soportadas"};
        }
        if (primero == '?') {
            throw Fallo{linea, columna,
                        "las claves complejas ('?') no están soportadas"};
        }
        if (primero == '%') {
            throw Fallo{linea, columna,
                        "las directivas ('%YAML' / '%TAG') no están soportadas"};
        }
        if (primero == '@' || primero == '`') {
            throw Fallo{linea, columna,
                        "el escalar comienza con un carácter reservado ('@' / '`')"};
        }
        if (texto.compare(0, 3, "---") == 0 || texto.compare(0, 3, "...") == 0) {
            throw Fallo{linea, columna,
                        "los documentos múltiples ('---' / '...') no están soportados"};
        }
        if (texto == "-" || (primero == '-' && texto.size() > 1 && texto[1] == ' ')) {
            throw Fallo{linea, columna,
                        "los elementos de secuencia ('- ') deben ir en su propia línea"};
        }

        if (primero != '\'' && primero != '"' &&
            buscarDosPuntos(texto) != std::string::npos) {
            throw Fallo{linea, columna,
                        "los mapas en línea ('clave: valor') no están soportados"};
        }

        nodo.tipo = TipoYaml::Escalar;
        nodo.escalar = analizarEscalar(texto, linea, columna);
        return nodo;
    }

    static std::string analizarEscalar(const std::string& texto, int linea,
                                       int columna) {
        if (texto.empty()) return "";
        if (texto[0] == '\'') return comillasSimples(texto, linea, columna);
        if (texto[0] == '"') return comillasDobles(texto, linea, columna);
        return texto;
    }

    static void verificarCierre(const std::string& texto, std::size_t cierre,
                                int linea, int columna) {
        for (std::size_t p = cierre + 1; p < texto.size(); ++p) {
            if (texto[p] != ' ') {
                throw Fallo{linea, columna + static_cast<int>(p),
                            "texto inesperado después de la comilla de cierre"};
            }
        }
    }

    static std::string comillasSimples(const std::string& texto, int linea,
                                       int columna) {
        std::string resultado;
        for (std::size_t p = 1; p < texto.size(); ++p) {
            char c = texto[p];
            if (c == '\'') {
                if (p + 1 < texto.size() && texto[p + 1] == '\'') {
                    resultado += '\'';
                    ++p;
                    continue;
                }
                verificarCierre(texto, p, linea, columna);
                return resultado;
            }
            resultado += c;
        }
        throw Fallo{linea, columna, "comilla simple sin cerrar"};
    }

    static std::string comillasDobles(const std::string& texto, int linea,
                                      int columna) {
        std::string resultado;
        for (std::size_t p = 1; p < texto.size(); ++p) {
            char c = texto[p];
            if (c == '\\') {
                if (p + 1 >= texto.size()) {
                    throw Fallo{linea, columna + static_cast<int>(p),
                                "escape incompleto al final de la línea"};
                }
                char escapado = texto[++p];
                switch (escapado) {
                    case '\\': resultado += '\\'; break;
                    case '"': resultado += '"'; break;
                    case '/': resultado += '/'; break;
                    case 'n': resultado += '\n'; break;
                    case 't': resultado += '\t'; break;
                    case 'r': resultado += '\r'; break;
                    case 'b': resultado += '\b'; break;
                    case 'f': resultado += '\f'; break;
                    case '0': resultado += '\0'; break;
                    default:
                        throw Fallo{linea, columna + static_cast<int>(p),
                                    std::string("escape no soportado '\\") +
                                        escapado + "'"};
                }
                continue;
            }
            if (c == '"') {
                verificarCierre(texto, p, linea, columna);
                return resultado;
            }
            resultado += c;
        }
        throw Fallo{linea, columna, "comilla doble sin cerrar"};
    }
};

}  // namespace

ResultadoYaml analizarYaml(const std::string& texto) {
    ResultadoYaml resultado;
    try {
        Parser parser(texto);
        resultado.raiz = parser.analizar();
        resultado.ok = true;
    } catch (const Fallo& fallo) {
        resultado.error = ErrorYaml{fallo.linea, fallo.columna, fallo.mensaje};
    }
    return resultado;
}

const YamlNodo* yamlBuscar(const YamlNodo& mapa, const std::string& clave) {
    if (mapa.tipo != TipoYaml::Mapa) return nullptr;
    for (const YamlNodo& hijo : mapa.hijos) {
        if (hijo.clave == clave) return &hijo;
    }
    return nullptr;
}

const char* nombreTipoYaml(TipoYaml tipo) {
    switch (tipo) {
        case TipoYaml::Escalar: return "escalar";
        case TipoYaml::Secuencia: return "secuencia";
        case TipoYaml::Mapa: return "mapa";
    }
    return "desconocido";
}
