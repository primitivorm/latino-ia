// manifiesto.cpp — ver manifiesto.h

#include "manifiesto.h"

#include <cctype>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <unordered_set>
#include <utility>

#include "yaml_latino.h"

namespace fs = std::filesystem;

namespace {

// Error interno de validación. Se convierte en ErrorManifiesto en
// analizarManifiesto().
struct Fallo {
    int linea;
    int columna;
    std::string mensaje;
};

[[noreturn]] void fallar(const YamlNodo& nodo, std::string mensaje) {
    throw Fallo{nodo.linea, nodo.columna, std::move(mensaje)};
}

std::string entreComillas(const std::string& texto) {
    return "`" + texto + "`";
}

// Nulos canónicos del subconjunto YAML (sección "Lógicos y nulos" del plan).
bool esNulo(const std::string& texto) {
    return texto == "~" || texto == "null" || texto == "nulo";
}

// Un mapa vacío puede llegar como Escalar vacío porque el parser representa
// `clave:` sin hijos así. Se trata como mapa vacío para que los campos
// opcionales usen sus valores predeterminados.
bool esMapaVacio(const YamlNodo& nodo) {
    return (nodo.tipo == TipoYaml::Mapa && nodo.hijos.empty()) ||
           (nodo.tipo == TipoYaml::Escalar && nodo.escalar.empty());
}

void exigirMapa(const YamlNodo& nodo, const std::string& nombre) {
    if (nodo.tipo == TipoYaml::Mapa || esMapaVacio(nodo)) return;
    fallar(nodo, entreComillas(nombre) + " debe ser un mapa");
}

void rechazarClavesDesconocidas(const YamlNodo& mapa,
                                std::initializer_list<const char*> permitidas,
                                const std::string& contexto) {
    for (const YamlNodo& entrada : mapa.hijos) {
        bool conocida = false;
        for (const char* permitida : permitidas) {
            if (entrada.clave == permitida) {
                conocida = true;
                break;
            }
        }
        if (!conocida) {
            std::string mensaje = "clave desconocida " + entreComillas(entrada.clave);
            if (!contexto.empty()) mensaje += " en " + entreComillas(contexto);
            fallar(entrada, mensaje);
        }
    }
}

const YamlNodo& requerido(const YamlNodo& mapa, const std::string& clave,
                          const std::string& nombre = "") {
    const YamlNodo* nodo = yamlBuscar(mapa, clave);
    if (nodo == nullptr) {
        const std::string etiqueta = nombre.empty() ? clave : nombre;
        fallar(mapa, "falta la clave obligatoria " + entreComillas(etiqueta));
    }
    return *nodo;
}

std::string escalar(const YamlNodo& nodo, const std::string& nombre) {
    if (nodo.tipo != TipoYaml::Escalar) {
        fallar(nodo, entreComillas(nombre) + " debe ser un escalar");
    }
    return nodo.escalar;
}

std::string escalarOpcional(const YamlNodo& mapa, const std::string& nombre,
                            const std::string& porDefecto) {
    const YamlNodo* nodo = yamlBuscar(mapa, nombre);
    if (nodo == nullptr) return porDefecto;
    std::string valor = escalar(*nodo, nombre);
    if (esNulo(valor)) return porDefecto;
    return valor;
}

// ---------------------------------------------------------------------------
// Validación de nombres, versiones y rutas
// ---------------------------------------------------------------------------

bool esNombreReservadoWindows(const std::string& nombre) {
    static const std::unordered_set<std::string> reservados = {
        "con",  "prn",  "aux",  "nul",  "com1", "com2", "com3", "com4",
        "com5", "com6", "com7", "com8", "com9", "lpt1", "lpt2", "lpt3",
        "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9",
    };

    std::string minusculas;
    minusculas.reserve(nombre.size());
    for (char c : nombre) {
        minusculas.push_back(
            static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return reservados.count(minusculas) != 0;
}

bool esDigito(char c) {
    return c >= '0' && c <= '9';
}

bool numeroSemverValido(const std::string& texto) {
    if (texto.empty()) return false;
    for (char c : texto) {
        if (!esDigito(c)) return false;
    }
    return texto.size() == 1 || texto[0] != '0';
}

bool identificadorSemverValido(const std::string& texto, bool numerico) {
    if (texto.empty()) return false;
    for (char c : texto) {
        const bool alfanumerico = esDigito(c) || (c >= 'A' && c <= 'Z') ||
                                  (c >= 'a' && c <= 'z');
        if (!alfanumerico && c != '-') return false;
    }
    if (numerico) {
        bool soloDigitos = true;
        for (char c : texto) {
            if (!esDigito(c)) {
                soloDigitos = false;
                break;
            }
        }
        if (soloDigitos && texto.size() > 1 && texto[0] == '0') return false;
    }
    return true;
}

bool listaSemverValida(const std::string& texto, bool numerico) {
    std::size_t inicio = 0;
    while (inicio <= texto.size()) {
        std::size_t fin = texto.find('.', inicio);
        if (fin == std::string::npos) fin = texto.size();
        std::string parte = texto.substr(inicio, fin - inicio);
        if (!identificadorSemverValido(parte, numerico)) return false;
        if (fin == texto.size()) break;
        inicio = fin + 1;
    }
    return true;
}

// MAYOR.MENOR.PARCHE con pre-release y build opcionales (SemVer 2.0).
bool versionValida(const std::string& version) {
    if (version.empty()) return false;

    std::string base = version;
    std::string build;
    std::size_t mas = version.find('+');
    if (mas != std::string::npos) {
        build = version.substr(mas + 1);
        base = version.substr(0, mas);
        if (build.empty()) return false;
        if (version.find('+', mas + 1) != std::string::npos) return false;
        if (!listaSemverValida(build, false)) return false;
    }

    std::string pre;
    std::size_t guion = base.find('-');
    if (guion != std::string::npos) {
        pre = base.substr(guion + 1);
        base = base.substr(0, guion);
        if (pre.empty()) return false;
        if (!listaSemverValida(pre, true)) return false;
    }

    std::size_t inicio = 0;
    int componentes = 0;
    while (inicio <= base.size()) {
        std::size_t fin = base.find('.', inicio);
        if (fin == std::string::npos) fin = base.size();
        std::string parte = base.substr(inicio, fin - inicio);
        if (!numeroSemverValido(parte)) return false;
        ++componentes;
        if (fin == base.size()) break;
        inicio = fin + 1;
    }
    return componentes == 3;
}

bool esSeparadorRuta(char c) {
    return c == '/' || c == '\\';
}

// Ruta relativa sin componentes `..` ni formas absolutas (Unix, Windows con
// unidad y UNC). Se evalúan ambos separadores para que el manifiesto sea
// portable aunque se valide en otro sistema.
bool rutaEntradaValida(const std::string& ruta) {
    if (ruta.empty()) return false;
    if (esSeparadorRuta(ruta[0])) return false;
    if (ruta.size() >= 2 && ruta[1] == ':' &&
        ((ruta[0] >= 'A' && ruta[0] <= 'Z') ||
         (ruta[0] >= 'a' && ruta[0] <= 'z'))) {
        return false;
    }

    std::size_t inicio = 0;
    while (inicio <= ruta.size()) {
        std::size_t fin = inicio;
        while (fin < ruta.size() && !esSeparadorRuta(ruta[fin])) ++fin;
        if (ruta.substr(inicio, fin - inicio) == "..") return false;
        if (fin == ruta.size()) break;
        inicio = fin + 1;
    }
    return true;
}

// Nombre de artefacto: un solo componente, sin extensión ni separadores.
bool salidaValida(const std::string& salida, std::string* motivo) {
    if (salida.empty()) {
        *motivo = "no puede estar vacío";
        return false;
    }
    for (char c : salida) {
        if (c == '.' || c == '/' || c == '\\') {
            *motivo = "no puede contener `.`, `/` ni `\\`";
            return false;
        }
        if (c == ':') {
            *motivo = "no puede contener `:`";
            return false;
        }
        if (std::isspace(static_cast<unsigned char>(c)) ||
            std::iscntrl(static_cast<unsigned char>(c))) {
            *motivo = "no puede contener espacios ni caracteres de control";
            return false;
        }
    }
    if (esNombreReservadoWindows(salida)) {
        *motivo = "no puede ser un nombre reservado de Windows";
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Lectura de campos del esquema
// ---------------------------------------------------------------------------

std::vector<std::string> leerAutores(const YamlNodo& paquete) {
    const YamlNodo* nodo = yamlBuscar(paquete, "autores");
    if (nodo == nullptr) return {};
    if (nodo->tipo == TipoYaml::Escalar &&
        (nodo->escalar.empty() || esNulo(nodo->escalar))) {
        return {};
    }
    if (nodo->tipo != TipoYaml::Secuencia) {
        fallar(*nodo, "`paquete.autores` debe ser una secuencia");
    }

    std::vector<std::string> autores;
    autores.reserve(nodo->hijos.size());
    for (const YamlNodo& elemento : nodo->hijos) {
        if (elemento.tipo != TipoYaml::Escalar) {
            fallar(elemento, "cada autor debe ser un escalar");
        }
        if (esNulo(elemento.escalar)) {
            fallar(elemento, "un autor no puede ser nulo");
        }
        autores.push_back(elemento.escalar);
    }
    return autores;
}

int leerOptimizacion(const YamlNodo& perfil, const std::string& nombre,
                     int porDefecto) {
    const YamlNodo* nodo = yamlBuscar(perfil, "optimizacion");
    if (nodo == nullptr) return porDefecto;
    if (nodo->tipo == TipoYaml::Escalar && esNulo(nodo->escalar)) {
        return porDefecto;
    }
    if (nodo->tipo != TipoYaml::Escalar || nodo->escalar.empty()) {
        fallar(*nodo, entreComillas(nombre) + " debe ser un entero entre 0 y 3");
    }

    int valor = 0;
    for (char c : nodo->escalar) {
        if (!esDigito(c)) {
            fallar(*nodo, entreComillas(nombre) + " debe ser un entero entre 0 y 3");
        }
        valor = valor * 10 + (c - '0');
        if (valor > 3) {
            fallar(*nodo, entreComillas(nombre) + " debe estar entre 0 y 3");
        }
    }
    return valor;
}

bool leerSimbolos(const YamlNodo& perfil, const std::string& nombre,
                  bool porDefecto) {
    const YamlNodo* nodo = yamlBuscar(perfil, "simbolos");
    if (nodo == nullptr) return porDefecto;
    if (nodo->tipo == TipoYaml::Escalar && esNulo(nodo->escalar)) {
        return porDefecto;
    }
    if (nodo->tipo != TipoYaml::Escalar) {
        fallar(*nodo, entreComillas(nombre) + " debe ser `cierto` o `falso`");
    }
    if (nodo->escalar == "cierto" || nodo->escalar == "true") return true;
    if (nodo->escalar == "falso" || nodo->escalar == "false") return false;
    fallar(*nodo,
           entreComillas(nombre) +
               " debe ser `cierto` o `falso` (también se aceptan `true` y `false`)");
}

void leerPerfil(const YamlNodo& perfiles, const std::string& clave,
                const std::string& nombreCompleto, PerfilManifiesto& destino) {
    const YamlNodo* nodo = yamlBuscar(perfiles, clave);
    if (nodo == nullptr) return;
    exigirMapa(*nodo, nombreCompleto);
    rechazarClavesDesconocidas(*nodo, {"optimizacion", "simbolos"},
                               nombreCompleto);
    destino.optimizacion = leerOptimizacion(
        *nodo, nombreCompleto + ".optimizacion", destino.optimizacion);
    destino.simbolos =
        leerSimbolos(*nodo, nombreCompleto + ".simbolos", destino.simbolos);
}

void leerTipoObjetivo(const YamlNodo& objetivo, bool* biblioteca) {
    const YamlNodo* nodo = yamlBuscar(objetivo, "tipo");
    if (nodo == nullptr) {
        *biblioteca = false;
        return;
    }
    std::string tipo = escalar(*nodo, "objetivo.tipo");
    if (esNulo(tipo) || tipo.empty()) tipo = "binario";

    if (tipo == "bin" || tipo == "binario") {
        *biblioteca = false;
        return;
    }
    if (tipo == "lib" || tipo == "biblioteca") {
        *biblioteca = true;
        return;
    }
    fallar(*nodo,
           "`objetivo.tipo` debe ser `binario`/`bin` o `biblioteca`/`lib`");
}

bool esUrlRemota(const std::string& ruta) {
    return ruta.rfind("http://", 0) == 0 ||
           ruta.rfind("https://", 0) == 0 ||
           ruta.rfind("git://", 0) == 0 ||
           ruta.rfind("ssh://", 0) == 0;
}

std::vector<DependenciaLocal> leerDependencias(const YamlNodo& raiz) {
    std::vector<DependenciaLocal> resultado;
    const YamlNodo* nodo = yamlBuscar(raiz, "dependencias");
    if (nodo == nullptr || esMapaVacio(*nodo)) return resultado;
    if (nodo->tipo != TipoYaml::Mapa) {
        fallar(*nodo, "`dependencias` debe ser un mapa de dependencias locales");
    }

    std::unordered_set<std::string> vistas;
    for (const YamlNodo& entrada : nodo->hijos) {
        const std::string& nombre = entrada.clave;
        if (!nombrePaqueteValido(nombre)) {
            fallar(entrada,
                   "`dependencias." + nombre +
                       "` debe cumplir ^[a-z][a-z0-9_-]{0,63}$ y no ser un "
                       "nombre reservado de Windows");
        }
        if (!vistas.insert(nombre).second) {
            fallar(entrada,
                   "dependencia duplicada " + entreComillas(nombre));
        }
        if (entrada.tipo != TipoYaml::Mapa) {
            fallar(entrada,
                   "`dependencias." + nombre +
                       "` debe ser un mapa con la clave `ruta` (dependencia "
                       "local)");
        }
        const std::string contexto = "dependencias." + nombre;
        for (const YamlNodo& campo : entrada.hijos) {
            if (campo.clave != "ruta") {
                fallar(campo,
                       "clave no soportada " + entreComillas(campo.clave) +
                           " en " + entreComillas(contexto) +
                           ": v1 solo soporta dependencias locales con `ruta`");
            }
        }
        const YamlNodo& rutaNodo = requerido(entrada, "ruta", contexto + ".ruta");
        std::string ruta = escalar(rutaNodo, contexto + ".ruta");
        if (ruta.empty() || esNulo(ruta)) {
            fallar(rutaNodo,
                   entreComillas(contexto + ".ruta") +
                       " es obligatorio y no puede estar vacío");
        }
        if (esUrlRemota(ruta)) {
            fallar(rutaNodo,
                   entreComillas(contexto + ".ruta") +
                       " no puede ser una URL remota: v1 solo soporta "
                       "dependencias locales");
        }
        resultado.push_back(DependenciaLocal{nombre, std::move(ruta)});
    }
    return resultado;
}

Manifiesto interpretar(const YamlNodo& raiz, const std::string& ruta,
                       const std::string& directorio) {
    if (raiz.tipo != TipoYaml::Mapa) {
        fallar(raiz, "la raíz del manifiesto debe ser un mapa");
    }

    rechazarClavesDesconocidas(raiz, {"paquete", "objetivo", "perfiles",
                                     "dependencias"},
                               "");

    Manifiesto manifiesto;
    manifiesto.ruta = ruta;
    manifiesto.directorio = directorio;
    manifiesto.dependencias = leerDependencias(raiz);

    // paquete
    const YamlNodo& paquete = requerido(raiz, "paquete");
    exigirMapa(paquete, "paquete");
    rechazarClavesDesconocidas(paquete,
                               {"nombre", "version", "descripcion", "autores",
                                "licencia"},
                               "paquete");

    const YamlNodo& nombreNodo =
        requerido(paquete, "nombre", "paquete.nombre");
    std::string nombre = escalar(nombreNodo, "paquete.nombre");
    if (nombre.empty() || esNulo(nombre)) {
        fallar(nombreNodo, "`paquete.nombre` es obligatorio y no puede estar vacío");
    }
    if (!nombrePaqueteValido(nombre)) {
        fallar(nombreNodo,
               "`paquete.nombre` debe cumplir ^[a-z][a-z0-9_-]{0,63}$ y no ser "
               "un nombre reservado de Windows");
    }
    manifiesto.paquete.nombre = nombre;

    const YamlNodo& versionNodo =
        requerido(paquete, "version", "paquete.version");
    std::string version = escalar(versionNodo, "paquete.version");
    if (version.empty() || esNulo(version)) {
        fallar(versionNodo,
               "`paquete.version` es obligatorio y no puede estar vacío");
    }
    if (!versionValida(version)) {
        fallar(versionNodo,
               "`paquete.version` debe ser MAYOR.MENOR.PARCHE con pre-release "
               "y build opcionales (por ejemplo, 0.1.0 o 1.2.3-beta+exp.sha)");
    }
    manifiesto.paquete.version = version;

    manifiesto.paquete.descripcion =
        escalarOpcional(paquete, "descripcion", "");
    manifiesto.paquete.autores = leerAutores(paquete);
    manifiesto.paquete.licencia = escalarOpcional(paquete, "licencia", "");

    // objetivo
    bool biblioteca = false;
    std::string entradaPredeterminada = "fuente/principal.lat";
    if (const YamlNodo* objetivo = yamlBuscar(raiz, "objetivo")) {
        exigirMapa(*objetivo, "objetivo");
        rechazarClavesDesconocidas(*objetivo, {"tipo", "entrada", "salida"},
                                   "objetivo");
        leerTipoObjetivo(*objetivo, &biblioteca);
        if (biblioteca) entradaPredeterminada = "fuente/biblioteca.lat";
    }
    manifiesto.objetivo.biblioteca = biblioteca;
    manifiesto.objetivo.salida = manifiesto.paquete.nombre;
    manifiesto.objetivo.entrada = entradaPredeterminada;

    if (const YamlNodo* objetivo = yamlBuscar(raiz, "objetivo")) {
        if (const YamlNodo* entrada = yamlBuscar(*objetivo, "entrada")) {
            std::string valor = escalar(*entrada, "objetivo.entrada");
            if (esNulo(valor)) {
                // Nulo en un campo opcional = no especificado: se conserva la
                // entrada predeterminada según el tipo.
            } else {
                if (valor.empty()) {
                    fallar(*entrada, "`objetivo.entrada` no puede estar vacío");
                }
                if (!rutaEntradaValida(valor)) {
                    fallar(*entrada,
                           "`objetivo.entrada` debe ser una ruta relativa sin "
                           "`..` ni rutas absolutas");
                }
                manifiesto.objetivo.entrada = valor;
            }
        }

        if (const YamlNodo* salida = yamlBuscar(*objetivo, "salida")) {
            std::string valor = escalar(*salida, "objetivo.salida");
            if (esNulo(valor)) {
                // Nulo = no especificado: se conserva `paquete.nombre`.
            } else {
                std::string motivo;
                if (!salidaValida(valor, &motivo)) {
                    fallar(*salida, "`objetivo.salida` " + motivo);
                }
                manifiesto.objetivo.salida = valor;
            }
        }
    }

    // perfiles
    if (const YamlNodo* perfiles = yamlBuscar(raiz, "perfiles")) {
        exigirMapa(*perfiles, "perfiles");
        rechazarClavesDesconocidas(*perfiles, {"depuracion", "produccion"},
                                   "perfiles");
        leerPerfil(*perfiles, "depuracion", "perfiles.depuracion",
                   manifiesto.depuracion);
        leerPerfil(*perfiles, "produccion", "perfiles.produccion",
                   manifiesto.produccion);
    }

    return manifiesto;
}

}  // namespace

// ^[a-z][a-z0-9_-]{0,63}$ sin nombres reservados de Windows. Pública para que
// `latino nuevo` valide igual que el esquema del manifiesto (fase P4).
bool nombrePaqueteValido(const std::string& nombre) {
    if (nombre.empty() || nombre.size() > 64) return false;
    if (nombre[0] < 'a' || nombre[0] > 'z') return false;
    for (char c : nombre) {
        const bool valido = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                            c == '_' || c == '-';
        if (!valido) return false;
    }
    return !esNombreReservadoWindows(nombre);
}

ResultadoManifiesto analizarManifiesto(const std::string& texto,
                                       const std::string& ruta,
                                       const std::string& directorio) {
    ResultadoManifiesto resultado;
    resultado.manifiesto.ruta = ruta;

    if (!directorio.empty()) {
        resultado.manifiesto.directorio = directorio;
    } else {
        fs::path padre = fs::path(ruta).parent_path();
        resultado.manifiesto.directorio = padre.empty() ? "." : padre.string();
    }

    ResultadoYaml yaml = analizarYaml(texto);
    if (!yaml.ok) {
        resultado.error = ErrorManifiesto{yaml.error.linea, yaml.error.columna,
                                          yaml.error.mensaje, ruta};
        return resultado;
    }

    try {
        resultado.manifiesto = interpretar(
            yaml.raiz, ruta, resultado.manifiesto.directorio);
        resultado.ok = true;
    } catch (const Fallo& fallo) {
        resultado.error =
            ErrorManifiesto{fallo.linea, fallo.columna, fallo.mensaje, ruta};
    }
    return resultado;
}

ResultadoManifiesto cargarManifiesto(const std::string& rutaArchivo) {
    std::ifstream entrada(rutaArchivo, std::ios::binary);
    if (!entrada) {
        ResultadoManifiesto resultado;
        resultado.manifiesto.ruta = rutaArchivo;
        resultado.error = ErrorManifiesto{
            0, 0, "no se pudo abrir el manifiesto " + entreComillas(rutaArchivo),
            rutaArchivo};
        return resultado;
    }

    std::ostringstream contenido;
    contenido << entrada.rdbuf();
    if (!entrada.good() && !entrada.eof()) {
        ResultadoManifiesto resultado;
        resultado.manifiesto.ruta = rutaArchivo;
        resultado.error = ErrorManifiesto{
            0, 0,
            "no se pudo leer el manifiesto " + entreComillas(rutaArchivo),
            rutaArchivo};
        return resultado;
    }

    return analizarManifiesto(contenido.str(), rutaArchivo);
}

ResultadoBusquedaManifiesto buscarManifiesto(const std::string& desde) {
    ResultadoBusquedaManifiesto resultado;

    std::error_code error;
    fs::path directorio = fs::absolute(fs::path(desde), error);
    if (error) {
        resultado.error = ErrorManifiesto{
            0, 0,
            "no se pudo resolver la ruta " + entreComillas(desde) + ": " +
                error.message(),
            desde};
        return resultado;
    }

    if (!fs::is_directory(directorio, error)) {
        if (fs::is_regular_file(directorio, error)) {
            directorio = directorio.parent_path();
        } else {
            resultado.error = ErrorManifiesto{
                0, 0,
                "no es un directorio ni un archivo " + entreComillas(desde),
                desde};
            return resultado;
        }
    }

    while (true) {
        const fs::path rutaYaml = directorio / "latino.yaml";
        const fs::path rutaYml = directorio / "latino.yml";
        const bool hayYaml = fs::is_regular_file(rutaYaml, error);
        const bool hayYml = fs::is_regular_file(rutaYml, error);

        if (hayYaml && hayYml) {
            resultado.error = ErrorManifiesto{
                0, 0,
                "hay dos manifiestos en " + entreComillas(directorio.string()) +
                    ": " + entreComillas("latino.yaml") + " y " +
                    entreComillas("latino.yml") +
                    "; deja solo uno para evitar ambigüedad",
                directorio.string()};
            return resultado;
        }
        if (hayYaml || hayYml) {
            const fs::path encontrado = hayYaml ? rutaYaml : rutaYml;
            resultado.ok = true;
            resultado.ruta = encontrado.string();
            resultado.directorio = directorio.string();
            return resultado;
        }

        const fs::path padre = directorio.parent_path();
        if (padre.empty() || padre == directorio) break;
        directorio = padre;
    }

    resultado.error = ErrorManifiesto{
        0, 0,
        "no se encontró " + entreComillas("latino.yaml") + " en " +
            entreComillas(desde) + " ni en sus directorios padres",
        desde};
    return resultado;
}

std::string formatearErrorManifiesto(const ErrorManifiesto& error) {
    std::ostringstream salida;
    if (!error.ruta.empty()) {
        salida << error.ruta;
        if (error.linea > 0) {
            salida << ":" << error.linea << ":" << error.columna;
        }
        salida << ": ";
    } else if (error.linea > 0) {
        salida << error.linea << ":" << error.columna << ": ";
    }
    salida << error.mensaje;
    return salida.str();
}

const PerfilManifiesto& perfilDe(const Manifiesto& manifiesto, Perfil perfil) {
    return perfil == Perfil::Produccion ? manifiesto.produccion
                                        : manifiesto.depuracion;
}
