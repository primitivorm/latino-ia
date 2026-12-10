// manejador_paquetes_produccion.cpp
//
// Dependencias de producción del manejador de paquetes (fase P6 de
// input/PLAN_MANEJADOR_PAQUETES.md): conecta `construirPaquete` con el driver
// real de compilación y con el ejecutor de procesos.
//
// Vive en su propio archivo para que `tests/test_manejador_paquetes.cpp`
// compile `manejador_paquetes.cpp` sin arrastrar el pipeline completo del
// compilador: las pruebas inyectan sus propios dobles en DependenciasPaquete
// y nunca referencian dependenciasReales().

#include "manejador_paquetes.h"

#include <string>
#include <vector>

#include "driver_compilacion.h"
#include "ejecutor_proceso.h"

DependenciasPaquete dependenciasReales() {
    DependenciasPaquete dependencias;
    dependencias.compilar = [](const OpcionesCompilacion& opciones) {
        return compilarArchivo(opciones);
    };
    dependencias.ejecutar =
        [](const std::string& ejecutable,
           const std::vector<std::string>& argumentos) {
            return ejecutarPrograma(ejecutable, argumentos);
        };
    return dependencias;
}
