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
    // Pases de optimización de IR en el backend LLVM.
    bool pasesIR = false;
    // Fase P5: false = comportamiento histórico de la CLI legada (D5). En ese
    // modo solo se emite `-O2` en GNU/Clang y MSVC no recibe ningún flag (así
    // se conservan las mediciones de paridad de la Fase L12 de PLAN_LLVM.md).
    // true = el perfil lo eligió el manejador de paquetes, que sí traduce
    // todos los ajustes (incluido `/O*` en MSVC) a banderas reales.
    bool aplicarPerfil = false;
};

inline const char* nombrePerfil(Perfil perfil) {
    return perfil == Perfil::Produccion ? "produccion" : "depuracion";
}

// Ajustes canónicos de un perfil cuando se elige desde el manejador de
// paquetes (tabla "Perfiles y banderas" del plan): `depuracion` no optimiza y
// conserva símbolos; `produccion` optimiza O2, sin símbolos y con pases de IR
// en LLVM. El manifiesto puede sobrescribir `optimizacion`/`simbolos` en P6.
inline AjustesPerfil ajustesDePerfil(Perfil perfil) {
    if (perfil == Perfil::Produccion)
        return AjustesPerfil{2, false, true, true};
    return AjustesPerfil{0, true, false, true};
}

// Ajustes históricos de la CLI legada: optimización 2, sin símbolos, sin
// pases de IR y sin traducir el perfil a `/O*` en MSVC.
inline AjustesPerfil ajustesLegado() {
    return AjustesPerfil{2, false, false, false};
}

#endif  // PERFIL_H
