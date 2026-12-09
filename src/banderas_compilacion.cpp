// banderas_compilacion.cpp — ver banderas_compilacion.h y la tabla "Perfiles
// y banderas" de input/PLAN_MANEJADOR_PAQUETES.md (fase P5).

#include "banderas_compilacion.h"

#include <algorithm>
#include <filesystem>

namespace fs = std::filesystem;

int nivelOptimizacion(const AjustesPerfil& ajustes) {
    return std::min(3, std::max(0, ajustes.optimizacion));
}

std::vector<std::string> banderasCompilacionC(const AjustesPerfil& ajustes,
                                              CompiladorC compilador) {
    std::vector<std::string> banderas;
    const int nivel = nivelOptimizacion(ajustes);

    if (compilador == CompiladorC::Gnu) {
        // Modo legado: mismo -O2 histórico, sin importar el nivel pedido.
        banderas.push_back(ajustes.aplicarPerfil
                               ? "-O" + std::to_string(nivel)
                               : "-O2");
        if (ajustes.simbolos) banderas.push_back("-g");
        return banderas;
    }

    if (ajustes.aplicarPerfil) {
        switch (nivel) {
            case 0: banderas.push_back("/Od"); break;
            case 1: banderas.push_back("/O1"); break;
            // MSVC no tiene /O3: el nivel 3 se mapea a /O2 (tabla del plan).
            default: banderas.push_back("/O2"); break;
        }
    }
    if (ajustes.simbolos) banderas.push_back("/Zi");
    return banderas;
}

std::string rutaPdb(const std::string& artefacto) {
    fs::path ruta(artefacto);
    ruta.replace_extension(".pdb");
    return ruta.generic_string();
}

std::vector<std::string> banderasEnlaceC(const AjustesPerfil& ajustes,
                                         CompiladorC compilador,
                                         const std::string& artefacto) {
    std::vector<std::string> banderas;
    if (compilador != CompiladorC::Msvc || !ajustes.simbolos) return banderas;

    // /Fd: admite la ruta entre comillas; se usa para que el PDB quede junto
    // al artefacto del perfil y no en el directorio de objetos temporal.
    banderas.push_back("/DEBUG");
    banderas.push_back("/Fd:\"" + rutaPdb(artefacto) + "\"");
    return banderas;
}

int nivelCodeGenLLVM(const AjustesPerfil& ajustes) {
    return nivelOptimizacion(ajustes);
}

bool usarPasesIRLLVM(const AjustesPerfil& ajustes) {
    return ajustes.pasesIR && nivelOptimizacion(ajustes) > 0;
}

int nivelPasesIRLLVM(const AjustesPerfil& ajustes) {
    return usarPasesIRLLVM(ajustes) ? nivelOptimizacion(ajustes) : 0;
}
