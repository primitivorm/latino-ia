// sesion_jit.cpp — ver sesion_jit.h (PLAN_REPL.md, R2).
//
// Reutiliza la misma preparación de LLJIT que ejecutarJit() (invocador_llvm.cpp,
// Fase L10 de input/PLAN_LLVM.md):
//   - En Windows los símbolos `lat_*` NO se resuelven con
//     DynamicLibrarySearchGenerator::GetForCurrentProcess(): MSVC no exporta
//     nada de un .exe sin .def/dllexport. Por eso el runtime se carga como
//     biblioteca DINÁMICA desde junto al ejecutable.
//   - En ELF/Mach-O el runtime ya está enlazado en el proceso; cargar otra
//     copia crearía una segunda instancia de las globales del runtime
//     (p.ej. g_excepcion_buf), así que se resuelve desde el proceso.
// PLAN_REPL.md (D9): además, en Windows se agrega GetForCurrentProcess como
// SEGUNDO generador para que las funciones de la CRT usadas por `externo`
// (abs, strlen, malloc, ...) resuelvan en el JIT.

#include "sesion_jit.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <llvm/ADT/SmallString.h>
#include <llvm/ExecutionEngine/Orc/ExecutionUtils.h>
#include <llvm/ExecutionEngine/Orc/LLJIT.h>
#include <llvm/ExecutionEngine/Orc/RTDyldObjectLinkingLayer.h>
#include <llvm/ExecutionEngine/Orc/ThreadSafeModule.h>
#include <llvm/ExecutionEngine/SectionMemoryManager.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/Error.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/TargetSelect.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

void inicializarTargetNativoUnaVez() {
    static bool inicializado = false;
    if (inicializado) return;
    llvm::InitializeNativeTarget();
    llvm::InitializeNativeTargetAsmPrinter();
    inicializado = true;
}

#ifdef _WIN32
// En Windows x64, `longjmp` (usado por `intentar`/`atrapar` y por la barrera
// del REPL) desenrolla con `RtlUnwindEx`, que busca cada marco en la tabla de
// funciones del proceso. El `RTDyldObjectLinkingLayer` de LLVM detecta la
// sección `.pdata` del objeto JIT y llama a `registerEHFrames`, pero
// `RTDyldMemoryManager` solo sabe registrarla con `__register_frame` (ELF/
// Mach-O) y en COFF no hace nada. Sin esa tabla, cualquier excepción que
// atraviese una función JIT intermedia termina con STATUS_BAD_FUNCTION_TABLE.
//
// Este gestor de memoria reproduce el registro nativo: calcula la misma
// `ImageBase` que `RuntimeDyldCOFFX86_64` usa para resolver las relocaciones
// ADDR32NB de `.pdata` (la menor dirección de sección cargada) y registra las
// entradas con `RtlAddFunctionTable`. `RuntimeDyld` llama a
// `registerEHFrames` después de resolver relocaciones y antes de aplicar
// permisos de página, así que la tabla aún es escribible y se puede ordenar
// por `BeginAddress` (requisito del desenrollador).
class GestorMemoriaJitWindows final : public llvm::SectionMemoryManager {
public:
    uint8_t* allocateCodeSection(uintptr_t Tam,
                                 unsigned Alineacion,
                                 unsigned IdSeccion,
                                 llvm::StringRef NombreSeccion) override {
        uint8_t* direccion = llvm::SectionMemoryManager::allocateCodeSection(
            Tam, Alineacion, IdSeccion, NombreSeccion);
        registrarSeccion(direccion);
        return direccion;
    }

    uint8_t* allocateDataSection(uintptr_t Tam,
                                 unsigned Alineacion,
                                 unsigned IdSeccion,
                                 llvm::StringRef NombreSeccion,
                                 bool SoloLectura) override {
        uint8_t* direccion = llvm::SectionMemoryManager::allocateDataSection(
            Tam, Alineacion, IdSeccion, NombreSeccion, SoloLectura);
        registrarSeccion(direccion);
        return direccion;
    }

    void registerEHFrames(uint8_t* Addr,
                          uint64_t LoadAddr,
                          size_t Tam) override {
        (void)LoadAddr;
        if (!Addr || baseImagen_ == static_cast<uintptr_t>(-1)) return;
        const size_t tamEntrada = sizeof(RUNTIME_FUNCTION);
        if (Tam < tamEntrada) return;
        const DWORD entradas = static_cast<DWORD>(Tam / tamEntrada);
        auto* tabla = reinterpret_cast<PRUNTIME_FUNCTION>(Addr);
        std::sort(tabla, tabla + entradas,
                  [](const RUNTIME_FUNCTION& a, const RUNTIME_FUNCTION& b) {
                      return a.BeginAddress < b.BeginAddress;
                  });
        if (RtlAddFunctionTable(tabla, entradas,
                                static_cast<DWORD64>(baseImagen_))) {
            tablas_.push_back({tabla, entradas});
        }
    }

    void deregisterEHFrames() override {
        for (const auto& tabla : tablas_)
            RtlDeleteFunctionTable(tabla.first);
        tablas_.clear();
        llvm::SectionMemoryManager::deregisterEHFrames();
    }

private:
    uintptr_t baseImagen_ = static_cast<uintptr_t>(-1);
    std::vector<std::pair<PRUNTIME_FUNCTION, DWORD>> tablas_;

    void registrarSeccion(uint8_t* direccion) {
        if (!direccion) return;
        const uintptr_t p = reinterpret_cast<uintptr_t>(direccion);
        if (baseImagen_ == static_cast<uintptr_t>(-1) || p < baseImagen_)
            baseImagen_ = p;
    }
};
#endif

}  // namespace

SesionJit::~SesionJit() = default;

std::unique_ptr<SesionJit> SesionJit::crear(std::string* error) {
    inicializarTargetNativoUnaVez();

    llvm::orc::LLJITBuilder constructorJit;
#ifdef _WIN32
    constructorJit.setObjectLinkingLayerCreator(
        [](llvm::orc::ExecutionSession& sesion,
           const llvm::Triple& triple)
            -> llvm::Expected<std::unique_ptr<llvm::orc::ObjectLayer>> {
            auto capa = std::make_unique<llvm::orc::RTDyldObjectLinkingLayer>(
                sesion,
                []() -> std::unique_ptr<llvm::RuntimeDyld::MemoryManager> {
                    return std::make_unique<GestorMemoriaJitWindows>();
                });
            if (triple.isOSBinFormatCOFF()) {
                capa->setOverrideObjectFlagsWithResponsibilityFlags(true);
                capa->setAutoClaimResponsibilityForObjectSymbols(true);
            }
            return std::unique_ptr<llvm::orc::ObjectLayer>(std::move(capa));
        });
#endif
    auto jit = constructorJit.create();
    if (!jit) {
        if (error) *error = "no se pudo crear el LLJIT: " + llvm::toString(jit.takeError());
        return nullptr;
    }

    std::unique_ptr<SesionJit> sesion(new SesionJit());
    sesion->jit_ = std::move(*jit);

    char prefijo = sesion->jit_->getDataLayout().getGlobalPrefix();

#ifdef _WIN32
    llvm::SmallString<260> rutaRuntimeDll(
        llvm::sys::path::parent_path(llvm::sys::fs::getMainExecutable(
            nullptr, reinterpret_cast<void*>(&SesionJit::crear))));
    llvm::sys::path::append(rutaRuntimeDll, LATINO_RUNTIME_ESTATICO_NOMBRE);
    auto generadorRuntime = llvm::orc::DynamicLibrarySearchGenerator::Load(
        rutaRuntimeDll.c_str(), prefijo);
    if (!generadorRuntime) {
        if (error)
            *error = "no se pudo resolver el runtime para el JIT: " +
                     llvm::toString(generadorRuntime.takeError());
        return nullptr;
    }
    sesion->jit_->getMainJITDylib().addGenerator(std::move(*generadorRuntime));

    // Segundo generador: símbolos exportados por las DLLs del proceso (CRT).
    // Es opcional: si falla, `externo` no resolverá funciones de la CRT, pero
    // el runtime de Latino sigue funcionando.
    auto generadorProceso =
        llvm::orc::DynamicLibrarySearchGenerator::GetForCurrentProcess(prefijo);
    if (generadorProceso)
        sesion->jit_->getMainJITDylib().addGenerator(std::move(*generadorProceso));
    else
        llvm::consumeError(generadorProceso.takeError());
#else
    auto generadorSimbolos =
        llvm::orc::DynamicLibrarySearchGenerator::GetForCurrentProcess(prefijo);
    if (!generadorSimbolos) {
        if (error)
            *error = "no se pudo resolver el runtime para el JIT: " +
                     llvm::toString(generadorSimbolos.takeError());
        return nullptr;
    }
    sesion->jit_->getMainJITDylib().addGenerator(std::move(*generadorSimbolos));
#endif

    return sesion;
}

bool SesionJit::agregarModulo(std::unique_ptr<llvm::Module> modulo,
                              std::unique_ptr<llvm::LLVMContext> contexto,
                              std::string* error) {
    if (!modulo || !contexto) {
        if (error) *error = "modulo o contexto nulo";
        return false;
    }
    // El módulo se generó sin target: el LLJIT conoce el triple y el
    // DataLayout nativos (modo --jit histórico funcionaba igual, pero fijarlos
    // aquí evita depender de que la capa ORC los reescriba).
    modulo->setTargetTriple(jit_->getTargetTriple().str());
    modulo->setDataLayout(jit_->getDataLayout());
    llvm::orc::ThreadSafeModule moduloSeguro(std::move(modulo), std::move(contexto));
    if (llvm::Error err = jit_->addIRModule(std::move(moduloSeguro))) {
        if (error) *error = llvm::toString(std::move(err));
        return false;
    }
    return true;
}

void* SesionJit::buscar(const std::string& nombre, std::string* error) {
    // R2 (PLAN_REPL.md): usar mangleAndIntern para respetar el prefijo de
    // plataforma (p.ej. '_' en Mach-O) en vez de asumir el nombre crudo.
    auto simbolo = jit_->lookupLinkerMangled(
        jit_->getMainJITDylib(), jit_->mangleAndIntern(nombre));
    if (!simbolo) {
        if (error) *error = llvm::toString(simbolo.takeError());
        return nullptr;
    }
    return simbolo->toPtr<void*>();
}

bool SesionJit::llamarVoid(const std::string& nombre, std::string* error) {
    void* direccion = buscar(nombre, error);
    if (!direccion) return false;
    using FnVoid = void (*)();
    reinterpret_cast<FnVoid>(direccion)();
    return true;
}
