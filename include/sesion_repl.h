// sesion_repl.h — orquestador de una sesión REPL de Latino (PLAN_REPL.md, R4).
//
// Mantiene el Programa acumulado de la sesión (variables, funciones, clases,
// estructuras, enums, macros, `incluir`/`importar` y `externo`), lo analiza
// semánticamente entero por celda, genera un módulo LLVM nuevo con
// GeneradorLLVM::generarCelda y lo agrega a un SesionJit persistente. Los
// símbolos internos de celdas anteriores nunca se vuelven a definir: se
// declaran externos y el JIT los resuelve.
//
// El host es responsable de dos cosas que el código generado no puede hacer:
//   - registrar las GlobalVariable del JIT como raíces del GC (D4), y
//   - instalar la barrera de recuperación del runtime alrededor de cada
//     llamada a la celda (D5). El setjmp vive en una función sin objetos C++
//     no triviales vivos entre el setjmp y la llamada.

#ifndef SESION_REPL_H
#define SESION_REPL_H

#include <memory>
#include <ostream>
#include <set>
#include <string>
#include <vector>

#include "ast.h"
#include "expandidor_macros.h"

class SesionJit;
struct LatValor;

// Estado de una celda evaluada. `Incompleta` no es un error: el front-end
// debe pedir más líneas y volver a llamar a evaluar() con el buffer completo.
enum class EstadoCelda {
    Ok,
    Incompleta,
    ErrorSintaxis,
    ErrorSemantico,
    ErrorRuntime,
    ErrorInterno,
};

struct ResultadoCelda {
    EstadoCelda estado = EstadoCelda::Ok;
    // Se imprimió el valor de la última expresión (eco estilo Julia).
    bool huboResultado = false;
    // Diagnóstico (útil sobre todo en pruebas; el usuario ya lo vio por
    // stderr/stdout).
    std::string mensaje;

    bool esOk() const { return estado == EstadoCelda::Ok; }
};

class SesionRepl {
public:
    // `salida` recibe el eco de resultados y la salida del programa;
    // `errores` los diagnósticos del parser/semántico/JIT que el host emite.
    // Si el backend LLVM JIT no se puede crear, la sesión queda inutilizable:
    // evaluar() devuelve ErrorInterno y errorInicial() explica el motivo.
    SesionRepl(std::ostream& salida, std::ostream& errores);
    ~SesionRepl();

    SesionRepl(const SesionRepl&) = delete;
    SesionRepl& operator=(const SesionRepl&) = delete;

    // Evalúa una celda completa (una o varias líneas ya unidas). No lanza:
    // los errores se reflejan en el ResultadoCelda y el estado de sesión se
    // conserva o se revierte según el tipo de error.
    ResultadoCelda evaluar(const std::string& fuente);

    // `:guardar` / `:cargar`: solo fuente, no el estado JIT.
    // `motivo` (opcional) recibe el detalle del fallo de escritura para que el
    // front-end lo muestre al usuario.
    bool guardar(const std::string& ruta, std::string* motivo = nullptr) const;
    ResultadoCelda cargar(const std::string& ruta);

    // `:reiniciar`: nuevo JIT y estado vacío (relanzando el preludio).
    void reiniciar();

    const std::string& errorInicial() const { return errorInicial_; }
    const std::vector<std::string>& celdas() const { return celdasFuente_; }

private:
    struct Simbolos {
        std::set<std::string> variables;
        std::set<std::string> funciones;
        std::set<std::string> metodos;  // "Clase.metodo"
        std::set<std::string> tipos;    // clases/estructuras/interfaces
        std::set<std::string> enums;
    };

    void crearPreludio();
    void recolectarSimbolos(Simbolos* destino) const;
    // Rehace el arreglo de raíces del GC con todas las globales del JIT.
    void actualizarRaices();
    // setjmp + llamada a la celda ya materializada (la dirección la resuelve
    // el llamador). Sin objetos C++ vivos entre el setjmp y la llamada (D5).
    bool ejecutarConBarrera(void* direccion, std::string* error);

    std::ostream& salida_;
    std::ostream& errores_;

    std::unique_ptr<SesionJit> jit_;
    // :reiniciar no destruye el LLJIT anterior en Windows (riesgo de
    // desenrollado): se conserva aquí y se documenta el crecimiento.
    std::vector<std::unique_ptr<SesionJit>> jitsJubilados_;

    Programa acumulado_;
    std::vector<std::string> celdasFuente_;
    Simbolos simbolos_;
    RegistroMacros macros_;
    std::set<std::string> archivosIncluidos_;

    // Arreglo estable registrado con lat_raices_empujar(): nunca se muta
    // mientras está registrado; al cambiar se saca el marco, se reasigna y se
    // vuelve a empujar.
    std::vector<LatValor*> celdasGlobales_;

    int indiceCelda_ = 0;
    std::string errorInicial_;
#ifdef _WIN32
    void* fibraHost_ = nullptr;
    bool fibraPropia_ = false;
#endif
};

#endif  // SESION_REPL_H
