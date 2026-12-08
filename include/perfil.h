// perfil.h
//
// Perfil de compilación del manejador de paquetes (ver
// input/PLAN_MANEJADOR_PAQUETES.md, fase P1).
//
// La CLI legada ("latino archivo.lat") usa los valores históricos del
// compilador: optimización 2, sin símbolos y sin pases de IR en LLVM. El
// manejador de paquetes es quien selecciona el perfil depuracion/produccion
// (fases P5-P7 del plan).

#ifndef PERFIL_H
#define PERFIL_H

enum class Perfil {
    Depuracion,
    Produccion,
};

// Ajustes efectivos que el driver propaga a los invocadores de C y LLVM.
struct AjustesPerfil {
    // Nivel de optimización 0..3.
    int optimizacion = 2;
    // Símbolos de depuración (-g / /Zi).
    bool simbolos = false;
    // Pases de optimización de IR en el backend LLVM. La CLI legada lo deja
    // en false para conservar el comportamiento previo a los perfiles.
    bool pasesIR = false;
};

inline const char* nombrePerfil(Perfil perfil) {
    return perfil == Perfil::Produccion ? "produccion" : "depuracion";
}

#endif  // PERFIL_H
