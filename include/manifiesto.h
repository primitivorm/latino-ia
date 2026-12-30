// manifiesto.h
//
// Esquema, valores predeterminados, validación y búsqueda de `latino.yaml`
// (ver input/PLAN_MANEJADOR_PAQUETES.md, fase P3).
//
// El parser de `yaml_latino` es puramente sintáctico: entrega escalares como
// texto. Este módulo decide qué claves existen, cuáles son obligatorias, sus
// tipos y valores predeterminados, y valida nombres, versiones y rutas. Los
// errores siempre llevan archivo, línea y columna (1-based) cuando proceden
// del documento.

#ifndef MANIFIESTO_H
#define MANIFIESTO_H

#include <string>
#include <vector>

#include "perfil.h"

// Error de lectura o validación del manifiesto. `linea`/`columna` quedan en 0
// para errores de E/S (por ejemplo, el archivo no existe).
struct ErrorManifiesto {
    int linea = 0;
    int columna = 0;
    std::string mensaje;
    std::string ruta;
};

// Ajustes de un perfil declarados en el manifiesto.
struct PerfilManifiesto {
    // Nivel de optimización 0..3.
    int optimizacion = 0;
    // Símbolos de depuración activos.
    bool simbolos = false;
};

struct PaqueteManifiesto {
    std::string nombre;
    std::string version;
    std::string descripcion;
    std::vector<std::string> autores;
    std::string licencia;
};

struct ObjetivoManifiesto {
    // false = `binario`, true = `biblioteca`.
    bool biblioteca = false;
    // Ruta relativa al directorio del manifiesto.
    std::string entrada;
    // Nombre del artefacto, sin extensión ni separadores.
    std::string salida;
};

// Dependencia local declarada en `dependencias.<nombre>.ruta` (PLAN_IA.md, IA11).
// Las dependencias remotas y el registro siguen fuera de alcance en v1.
struct DependenciaLocal {
    std::string nombre;
    std::string ruta;
};

struct Manifiesto {
    // Ruta y directorio del archivo del que se cargó el manifiesto.
    std::string ruta;
    std::string directorio;

    PaqueteManifiesto paquete;
    ObjetivoManifiesto objetivo;
    std::vector<DependenciaLocal> dependencias;

    // Valores predeterminados del plan: depuracion {0, cierto} y
    // produccion {2, falso}.
    PerfilManifiesto depuracion{0, true};
    PerfilManifiesto produccion{2, false};
};

struct ResultadoManifiesto {
    bool ok = false;
    Manifiesto manifiesto;
    ErrorManifiesto error;
};

struct ResultadoBusquedaManifiesto {
    bool ok = false;
    // Ruta del manifiesto encontrado (absoluta).
    std::string ruta;
    // Directorio que lo contiene (absoluto).
    std::string directorio;
    ErrorManifiesto error;
};

// Analiza y valida un manifiesto a partir de su texto. `ruta` se usa en los
// mensajes de error y para derivar el directorio base si `directorio` queda
// vacío.
ResultadoManifiesto analizarManifiesto(const std::string& texto,
                                       const std::string& ruta = "latino.yaml",
                                       const std::string& directorio = "");

// Lee y valida `rutaArchivo`. Devuelve un error de E/S (sin línea/columna) si
// el archivo no se puede abrir.
ResultadoManifiesto cargarManifiesto(const std::string& rutaArchivo);

// Busca `latino.yaml` en `desde` y, si no está, en sus directorios padres
// hasta la raíz. Se acepta `latino.yml` como alternativa; si ambos existen en
// el mismo directorio, es un error de ambigüedad. Si `desde` es un archivo, se
// parte de su directorio.
ResultadoBusquedaManifiesto buscarManifiesto(const std::string& desde);

// Formatea un error como `ruta:linea:columna: mensaje`.
std::string formatearErrorManifiesto(const ErrorManifiesto& error);

// Devuelve los ajustes del perfil pedido.
const PerfilManifiesto& perfilDe(const Manifiesto& manifiesto, Perfil perfil);

// Valida un nombre de paquete: `^[a-z][a-z0-9_-]{0,63}$` y sin nombres
// reservados de Windows. La comparten la validación del manifiesto y
// `latino nuevo` (fase P4).
bool nombrePaqueteValido(const std::string& nombre);

#endif  // MANIFIESTO_H
