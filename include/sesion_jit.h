// sesion_jit.h — sesión LLJIT persistente para el REPL (PLAN_REPL.md, R2).
//
// Encapsula la creación de un llvm::orc::LLJIT, la resolución del runtime de
// Latino (en Windows, latino_runtime_estatico.dll cargada por ruta junto al
// ejecutable; en ELF/Mach-O, los símbolos del propio proceso) y la búsqueda
// de símbolos ya materializados. A diferencia de ejecutarJit() (modo --jit,
// invocador_llvm.cpp), la sesión NO se destruye entre celdas: cada celda
// agrega un módulo nuevo y los símbolos de las celdas anteriores quedan
// disponibles para las siguientes.

#ifndef SESION_JIT_H
#define SESION_JIT_H

#include <memory>
#include <string>

namespace llvm {
class LLVMContext;
class Module;
namespace orc {
class LLJIT;
}  // namespace orc
}  // namespace llvm

class SesionJit {
public:
    ~SesionJit();

    SesionJit(const SesionJit&) = delete;
    SesionJit& operator=(const SesionJit&) = delete;

    // Crea el LLJIT, inicializa el target nativo y registra el generador de
    // símbolos del runtime. Devuelve nullptr y escribe 'error' si falla.
    static std::unique_ptr<SesionJit> crear(std::string* error);

    // Toma posesión del módulo y de su contexto y lo agrega al JIT. El módulo
    // queda materializado para siempre (la sesión no lo descarta).
    bool agregarModulo(std::unique_ptr<llvm::Module> modulo,
                       std::unique_ptr<llvm::LLVMContext> contexto,
                       std::string* error);

    // Dirección de un símbolo ya materializado (nombre sin manglar: la sesión
    // aplica el prefijo de la plataforma). nullptr y 'error' si no existe.
    void* buscar(const std::string& nombre, std::string* error);

    // Llama a un símbolo `void(void)` ya materializado (la función de una
    // celda). false y 'error' si el símbolo no existe.
    bool llamarVoid(const std::string& nombre, std::string* error);

    llvm::orc::LLJIT& lljit() { return *jit_; }

private:
    SesionJit() = default;

    std::unique_ptr<llvm::orc::LLJIT> jit_;
};

#endif  // SESION_JIT_H
