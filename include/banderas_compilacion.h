// banderas_compilacion.h
//
// Traducción pura de un AjustesPerfil a banderas de compilación para los
// invocadores de C (GNU/Clang y MSVC) y LLVM (fase P5 de
// input/PLAN_MANEJADOR_PAQUETES.md).
//
// Las funciones no tocan el sistema de archivos ni lanzan procesos: los
// invocadores consumen estas listas y las suites de prueba pueden verificar
// la tabla "Perfiles y banderas" del plan sin invocar a cl.exe/gcc.

#ifndef BANDERAS_COMPILACION_H
#define BANDERAS_COMPILACION_H

#include <string>
#include <vector>

#include "perfil.h"

enum class CompiladorC {
    Gnu,   // gcc/clang/cc: -O*, -g
    Msvc,  // cl.exe: /Od../O2, /Zi, /DEBUG, /Fd
};

// Nivel de optimización acotado a 0..3 (el manifiesto ya lo valida, pero los
// invocadores no deben producir banderas absurdas si alguien construye los
// ajustes a mano).
int nivelOptimizacion(const AjustesPerfil& ajustes);

// Banderas de compilación del backend C:
//
//   GNU/Clang: -O0/-O1/-O2/-O3 y -g si hay símbolos.
//   MSVC:      /Od, /O1, /O2 (el nivel 3 también usa /O2) y /Zi.
//
// En modo legado (AjustesPerfil::aplicarPerfil == false) se conserva el
// comportamiento histórico de la CLI: `-O2` en GNU/Clang y ningún flag de
// optimización en MSVC.
std::vector<std::string> banderasCompilacionC(const AjustesPerfil& ajustes,
                                              CompiladorC compilador);

// Banderas adicionales del paso de enlace. Solo MSVC las necesita cuando hay
// símbolos: /DEBUG y el PDB explícito /Fd:"<artefacto>.pdb". GNU/Clang no
// requieren nada extra y devuelven una lista vacía.
std::vector<std::string> banderasEnlaceC(const AjustesPerfil& ajustes,
                                         CompiladorC compilador,
                                         const std::string& artefacto);

// Ruta del PDB derivada del artefacto: misma ruta, extensión `.pdb`.
// (por ejemplo `destino/depuracion/hola_mundo.exe` ->
// `destino/depuracion/hola_mundo.pdb`).
std::string rutaPdb(const std::string& artefacto);

// Nivel de `CodeGenOpt` de LLVM (0 = None, 1 = Less, 2 = Default,
// 3 = Aggressive). La CLI legada usa el nivel 2, igual que antes de P5.
int nivelCodeGenLLVM(const AjustesPerfil& ajustes);

// Pases de optimización de IR: solo en el camino del manejador de paquetes
// (`pasesIR`) y con optimización > 0. La CLI legada los mantiene desactivados
// para no alterar la paridad de la Fase L12 de PLAN_LLVM.md.
bool usarPasesIRLLVM(const AjustesPerfil& ajustes);

// Nivel de los pases de IR (O1/O2/O3) o 0 si no se aplican.
int nivelPasesIRLLVM(const AjustesPerfil& ajustes);

#endif  // BANDERAS_COMPILACION_H
