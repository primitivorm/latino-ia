// driver_compilacion.h
//
// Pipeline de compilación reutilizable, extraído de src/main.cpp en la fase
// P1 de input/PLAN_MANEJADOR_PAQUETES.md. La CLI legada y el manejador de
// paquetes llaman a compilarArchivo() con opciones ya resueltas.

#ifndef DRIVER_COMPILACION_H
#define DRIVER_COMPILACION_H

#include <string>
#include <set>
#include <vector>

#include "perfil.h"

struct Programa;

struct OpcionesCompilacion {
    // Archivo .lat de entrada.
    std::string rutaFuente;
    // Salida solicitada explícitamente. Vacío = derivar del nombre del fuente
    // (y, en la CLI legada, ejecutar automáticamente si hay principal/inicio).
    std::string salida;
    // Carpeta del runtime. Vacío = usar LATINO_RUNTIME_DIR (config.h).
    std::string runtimeDir;
    // "c" o "llvm". Vacío = backendPorDefecto().
    std::string backend;
    // Ajustes de optimización/símbolos. La CLI legada usa `ajustesLegado()`
    // (comportamiento histórico); el manejador de paquetes usa
    // `ajustesDePerfil()` o los valores del manifiesto (fases P5-P7).
    AjustesPerfil perfil;

    bool modoAst = false;
    bool soloC = false;
    bool soloIr = false;
    bool modoJit = false;

    // Argumentos que recibe principal(argc, argv)/inicio al ejecutar.
    std::vector<std::string> argumentosPrograma;

    // Rutas de búsqueda adicionales para `incluir` provenientes de dependencias
    // locales resueltas desde `latino.yaml` (PLAN_IA.md, IA11). Cada entrada
    // es un par (nombre_paquete, directorio_absoluto).
    std::vector<std::pair<std::string, std::string>> rutasDependencias;
};

// Backend compilado por defecto: "llvm" si este build incluye LLVM, si no "c".
std::string backendPorDefecto();

// Ejecuta el pipeline completo (lexer → parser → módulos → macros → semántico
// → backend C/LLVM) y produce el artefacto pedido. Devuelve 0 en éxito, 1 en
// error de compilación/E/S y 2 en una combinación de opciones inválida. Los
// mensajes se reportan por stderr.
int compilarArchivo(const OpcionesCompilacion& opciones);

// Expande inclusiones .lat y conserva el conjunto de archivos ya visitados.
// Se comparte entre la CLI y las celdas del REPL.
bool procesarInclusionesLat(Programa& programa, const std::string& dirBase,
                            std::set<std::string>& visitados);

#endif  // DRIVER_COMPILACION_H
