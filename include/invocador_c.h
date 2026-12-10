// invocador_c.h
//
// Invoca al compilador de C del sistema para transformar el código C generado
// por el GeneradorC en un ejecutable, enlazándolo con el runtime de Latino.

#ifndef INVOCADOR_C_H
#define INVOCADOR_C_H

#include <string>
#include <vector>

#include "perfil.h"

struct OpcionesC {
    // Carpeta del runtime (latino.h / latino.c). Vacío = usar LATINO_RUNTIME_DIR.
    std::string runtimeDir;
    // Ajustes del perfil de compilación (fases P1/P5 de
    // input/PLAN_MANEJADOR_PAQUETES.md). La CLI legada mantiene el
    // comportamiento histórico (`AjustesPerfil::aplicarPerfil == false`);
    // el manejador de paquetes usa `ajustesDePerfil()` y obtiene -O*/-g o
    // /O*/Zi/DEBUG/Fd (ver banderas_compilacion.h).
    AjustesPerfil perfil;
    // PLAN_FFI.md (F5): bibliotecas nombradas por "externo enlazar \"lib\"".
    // En MSVC no se usan (el propio .c ya lleva "#pragma comment(lib,...)");
    // en GNU/Clang se agregan como "-l<lib>" a la línea de enlace.
    std::vector<std::string> bibliotecasEnlazar;
};

// Compila `archivoC` (que hace #include "latino.h") y lo enlaza con el runtime
// para producir `salidaExe`. Devuelve 0 si el ejecutable se generó; un valor
// distinto de cero en caso de error (los mensajes se reportan por stderr).
int compilarAEjecutable(const std::string& archivoC, const std::string& salidaExe,
                        const OpcionesC& opciones);

#endif  // INVOCADOR_C_H
