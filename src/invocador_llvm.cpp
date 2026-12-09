// invocador_llvm.cpp — ver invocador_llvm.h
//
// Verificado contra LLVM 18.1.6 real (vcpkg, x64-windows-release, ver Fase
// L1 de input/PLAN_LLVM.md). Notas de esa verificación:
//   - getDefaultTargetTriple() vive en llvm/TargetParser/Host.h en 18.x.
//   - El tipo de archivo a emitir es el enum class llvm::CodeGenFileType
//     (llvm/Support/CodeGen.h), valor ObjectFile — NO llvm::CGFT_ObjectFile
//     (nombre de la API vieja).
//   - El raw_fd_ostream del objeto debe cerrarse (destruirse) ANTES de
//     invocar al linker: en Windows, cl.exe/link.exe fallan con
//     "no se puede abrir el archivo" si este proceso todavía tiene el
//     objeto abierto para escritura.

#include "invocador_llvm.h"

#include <filesystem>
#include <iostream>
#include <memory>
#include <system_error>

#include <llvm/ADT/SmallString.h>
#include <llvm/Analysis/CGSCCPassManager.h>
#include <llvm/Analysis/LoopAnalysisManager.h>
#include <llvm/ExecutionEngine/Orc/ExecutionUtils.h>
#include <llvm/ExecutionEngine/Orc/LLJIT.h>
#include <llvm/ExecutionEngine/Orc/ThreadSafeModule.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/LegacyPassManager.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/PassManager.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Support/Error.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/Target/TargetOptions.h>
#include <llvm/TargetParser/Host.h>

#include "banderas_compilacion.h"
#include "invocador_c.h"

namespace fs = std::filesystem;

namespace {

// Inicializa una sola vez el target nativo (la arquitectura de la máquina
// que ejecuta latino.exe). No se contempla cross-compilación de target en
// el alcance de este plan.
void inicializarTargetNativoUnaVez() {
    static bool inicializado = false;
    if (inicializado) return;
    llvm::InitializeNativeTarget();
    llvm::InitializeNativeTargetAsmPrinter();
    inicializado = true;
}

// Fase P5: nivel 0..3 del perfil -> CodeGenOptLevel. La CLI legada aporta el
// nivel 2 (Default), exactamente el comportamiento previo a los perfiles.
llvm::CodeGenOptLevel aNivelCodeGen(int nivel) {
    switch (nivel) {
        case 0: return llvm::CodeGenOptLevel::None;
        case 1: return llvm::CodeGenOptLevel::Less;
        case 3: return llvm::CodeGenOptLevel::Aggressive;
        default: return llvm::CodeGenOptLevel::Default;
    }
}

llvm::OptimizationLevel aNivelPasesIR(int nivel) {
    switch (nivel) {
        case 1: return llvm::OptimizationLevel::O1;
        case 3: return llvm::OptimizationLevel::O3;
        default: return llvm::OptimizationLevel::O2;
    }
}

// Pipeline de optimización de IR (nuevo PassManager de LLVM). Solo se ejecuta
// en el camino del manejador de paquetes (ver usarPasesIRLLVM): la CLI legada
// conserva el módulo sin pases para no alterar la paridad de la Fase L12.
void aplicarPasesIR(llvm::Module& modulo, llvm::TargetMachine& maquina, int nivel) {
    llvm::PassBuilder constructor(&maquina);
    llvm::LoopAnalysisManager analisisBucles;
    llvm::FunctionAnalysisManager analisisFunciones;
    llvm::CGSCCAnalysisManager analisisCgscc;
    llvm::ModuleAnalysisManager analisisModulo;
    constructor.registerModuleAnalyses(analisisModulo);
    constructor.registerCGSCCAnalyses(analisisCgscc);
    constructor.registerFunctionAnalyses(analisisFunciones);
    constructor.registerLoopAnalyses(analisisBucles);
    constructor.crossRegisterProxies(analisisBucles, analisisFunciones,
                                     analisisCgscc, analisisModulo);

    llvm::ModulePassManager pases =
        constructor.buildPerModuleDefaultPipeline(aNivelPasesIR(nivel));
    pases.run(modulo, analisisModulo);
}

}  // namespace

int compilarLLVMAEjecutable(llvm::Module& modulo, const std::string& salidaExe,
                            const OpcionesLLVM& opciones) {
    inicializarTargetNativoUnaVez();

    std::string triple = llvm::sys::getDefaultTargetTriple();
    modulo.setTargetTriple(triple);

    std::string errorTarget;
    const llvm::Target* target = llvm::TargetRegistry::lookupTarget(triple, errorTarget);
    if (!target) {
        std::cerr << "Error: no se encontró un target de LLVM para '" << triple
                  << "': " << errorTarget << std::endl;
        return 1;
    }

    llvm::TargetOptions opcionesTarget;
    // Fase P5: el nivel de optimización del perfil llega al CodeGen del
    // TargetMachine (None/Less/Default/Aggressive).
    std::unique_ptr<llvm::TargetMachine> maquina(target->createTargetMachine(
        triple, "generic", "", opcionesTarget, llvm::Reloc::PIC_, std::nullopt,
        aNivelCodeGen(nivelCodeGenLLVM(opciones.perfil))));
    if (!maquina) {
        std::cerr << "Error: no se pudo crear el TargetMachine de LLVM para '"
                  << triple << "'." << std::endl;
        return 1;
    }
    modulo.setDataLayout(maquina->createDataLayout());

    // Fase P5: pases de IR opcionales (perfil produccion del manejador). Se
    // aplican antes de emitir el objeto, con el TargetMachine ya configurado
    // para que los análisis dependientes del target sean correctos.
    if (usarPasesIRLLVM(opciones.perfil))
        aplicarPasesIR(modulo, *maquina, nivelPasesIRLLVM(opciones.perfil));

    // ".obj" (no ".o") para que cl.exe la reconozca sin advertencia; gcc/
    // clang no distinguen por extensión al enlazar un objeto ya compilado.
    fs::path rutaObj = fs::temp_directory_path() / "latino_llvm_obj.obj";
    {
        std::error_code ec;
        llvm::raw_fd_ostream flujoObj(rutaObj.string(), ec, llvm::sys::fs::OF_None);
        if (ec) {
            std::cerr << "Error: no se pudo abrir " << rutaObj << " para escritura: "
                      << ec.message() << std::endl;
            return 1;
        }

        llvm::legacy::PassManager pm;
        if (maquina->addPassesToEmitFile(pm, flujoObj, nullptr, llvm::CodeGenFileType::ObjectFile)) {
            std::cerr << "Error: el TargetMachine no puede emitir archivos de "
                         "objeto para el target '" << triple << "'." << std::endl;
            return 1;
        }
        pm.run(modulo);
        // flujoObj (y por tanto el descriptor de archivo) se cierra al salir
        // de este bloque, ANTES de invocar al linker más abajo — en Windows,
        // dejar el archivo abierto aquí hace que cl.exe/link.exe fallen con
        // "no se puede abrir el archivo" al intentar leerlo.
    }

    // Reutiliza el mismo paso de enlace que ya usa el backend de C: el
    // compilador de C del sistema (cl.exe/VsDevCmd o cc/gcc/clang) acepta
    // tanto fuentes .c como objetos .obj/.o en la misma línea de enlace, así
    // que compilarAEjecutable no necesita saber que este archivo vino de
    // LLVM en vez de GeneradorC.
    OpcionesC opcionesC;
    opcionesC.runtimeDir = opciones.runtimeDir;
    opcionesC.perfil = opciones.perfil;
    opcionesC.bibliotecasEnlazar = opciones.bibliotecasEnlazar;  // PLAN_FFI.md (F6)
    return compilarAEjecutable(rutaObj.string(), salidaExe, opcionesC);
}

int ejecutarJit(std::unique_ptr<llvm::Module> modulo, std::unique_ptr<llvm::LLVMContext> contexto,
                const std::vector<std::string>& argumentos) {
    inicializarTargetNativoUnaVez();

    auto jit = llvm::orc::LLJITBuilder().create();
    if (!jit) {
        std::cerr << "Error: no se pudo crear el LLJIT: " << llvm::toString(jit.takeError())
                  << std::endl;
        return 1;
    }

    // Resuelve lat_set_args/lat_abi_verificar/lat_escribir/... contra
    // latino_runtime_estatico (Decisión 4 del plan).
    //
    // Hallazgo real (ver el comentario extenso junto al target
    // latino_runtime_estatico en el CMakeLists.txt raíz): en Windows,
    // DynamicLibrarySearchGenerator::GetForCurrentProcess() resuelve vía
    // GetProcAddress() sobre el propio latino.exe, que nunca exporta nada
    // (MSVC no exporta símbolos de un .exe sin un .def/dllexport
    // explícitos) -- por eso no basta enlazar el runtime dentro de
    // latino.exe (STATIC): en Windows hay que cargarlo como biblioteca
    // DINÁMICA desde junto al ejecutable, no desde "el proceso actual".
#ifdef _WIN32
    llvm::SmallString<260> rutaRuntimeDll(
        llvm::sys::path::parent_path(llvm::sys::fs::getMainExecutable(
            nullptr, reinterpret_cast<void*>(&ejecutarJit))));
    llvm::sys::path::append(rutaRuntimeDll, LATINO_RUNTIME_ESTATICO_NOMBRE);
    auto generadorSimbolos = llvm::orc::DynamicLibrarySearchGenerator::Load(
        rutaRuntimeDll.c_str(), (*jit)->getDataLayout().getGlobalPrefix());
#else
    // En ELF/Mach-O el runtime ya está cargado como dependencia del driver.
    // Cargar la copia junto al ejecutable crearía una segunda instancia con
    // globales distintos (p.ej. g_excepcion_buf) de los usados por lat_lanzar.
    auto generadorSimbolos = llvm::orc::DynamicLibrarySearchGenerator::GetForCurrentProcess(
        (*jit)->getDataLayout().getGlobalPrefix());
#endif
    if (!generadorSimbolos) {
        std::cerr << "Error: no se pudo resolver el runtime para el JIT: "
                  << llvm::toString(generadorSimbolos.takeError()) << std::endl;
        return 1;
    }
    (*jit)->getMainJITDylib().addGenerator(std::move(*generadorSimbolos));

    // ThreadSafeModule toma posesión tanto del módulo como del contexto --
    // ambos deben seguir vivos mientras el JIT los use, cosa que ya
    // garantiza el propio ThreadSafeModule/LLJIT.
    llvm::orc::ThreadSafeModule moduloSeguro(std::move(modulo), std::move(contexto));
    if (llvm::Error err = (*jit)->addIRModule(std::move(moduloSeguro))) {
        std::cerr << "Error: no se pudo agregar el módulo al JIT: " << llvm::toString(std::move(err))
                  << std::endl;
        return 1;
    }

    auto simboloMain = (*jit)->lookup("main");
    if (!simboloMain) {
        std::cerr << "Error: no se encontró el símbolo 'main' en el módulo JIT: "
                  << llvm::toString(simboloMain.takeError()) << std::endl;
        return 1;
    }

    // El main generado recibe los argumentos de ejecución igual que el
    // ejecutable AOT. El almacenamiento estático mantiene vivo argv mientras
    // lat_set_args conserva su dirección en una global del runtime.
    using FnMain = int (*)(int, char**);
    FnMain fnMain = simboloMain->toPtr<FnMain>();
    static std::vector<std::string> valoresJit;
    static std::vector<char*> argvJit;
    valoresJit.clear();
    valoresJit.reserve(argumentos.size() + 1);
    valoresJit.emplace_back("latino_jit");
    valoresJit.insert(valoresJit.end(), argumentos.begin(), argumentos.end());
    argvJit.clear();
    argvJit.reserve(valoresJit.size() + 1);
    for (std::string& valor : valoresJit)
        argvJit.push_back(valor.data());
    argvJit.push_back(nullptr);
    return fnMain(static_cast<int>(valoresJit.size()), argvJit.data());
}
