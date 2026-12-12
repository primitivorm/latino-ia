// test_sesion_jit.cpp — pruebas unitarias de SesionJit (PLAN_REPL.md, R2).
//
// Solo se compila/registra cuando LATINO_LLVM_BACKEND está habilitado.
// Verifica con LLVM real:
//   1. SesionJit::crear inicializa el LLJIT y expone lljit().
//   2. Un módulo posterior que referencia una función y una global de un
//      módulo agregado antes resuelve y ejecuta correctamente; LLJIT persiste
//      entre módulos sin recrear ni mover las globales ya materializadas.
//   3. Los símbolos del runtime de Latino (lat_abi_verificar,
//      lat_registro_cantidad) se resuelven contra el mismo runtime del
//      proceso (sin sombreo en Windows) y los símbolos de la CRT (abs)
//      resuelven vía GetForCurrentProcess.
//   4. buscar / llamarVoid / agregarModulo reportan errores limpiamente ante
//      entradas inválidas o símbolos ausentes.

#include <cstddef>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <utility>

#include <llvm/ExecutionEngine/Orc/LLJIT.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>

#include "sesion_jit.h"

extern "C" {
#include "latino.h"
}

static int g_fallos = 0;
static int g_checks = 0;

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            ++g_fallos;                                                        \
            std::cerr << "  FALLO [linea " << __LINE__ << "]: " << msg << "\n"; \
        }                                                                      \
    } while (0)

static void prueba_modulos_incrementales_y_persistencia() {
    std::string error;
    std::unique_ptr<SesionJit> sesion = SesionJit::crear(&error);
    CHECK(sesion != nullptr, "SesionJit::crear debe tener exito: " << error);
    if (!sesion) return;

    CHECK(!sesion->lljit().getTargetTriple().str().empty(),
          "lljit() debe exponer un target triple valido");

    // Módulo 1: define global @estado = 40 y función i64 @doble(i64).
    auto ctx1 = std::make_unique<llvm::LLVMContext>();
    auto mod1 = std::make_unique<llvm::Module>("r2_modulo_1", *ctx1);
    llvm::IRBuilder<> b1(*ctx1);

    auto* estado1 = new llvm::GlobalVariable(
        *mod1, b1.getInt64Ty(), /*isConstant=*/false,
        llvm::GlobalValue::ExternalLinkage, b1.getInt64(40), "estado");
    (void)estado1;

    llvm::FunctionType* fnDobleTy =
        llvm::FunctionType::get(b1.getInt64Ty(), {b1.getInt64Ty()}, false);
    llvm::Function* fnDoble = llvm::Function::Create(
        fnDobleTy, llvm::Function::ExternalLinkage, "doble", mod1.get());
    llvm::BasicBlock* entry1 = llvm::BasicBlock::Create(*ctx1, "entrada", fnDoble);
    b1.SetInsertPoint(entry1);
    llvm::Value* arg = fnDoble->getArg(0);
    b1.CreateRet(b1.CreateMul(arg, b1.getInt64(2)));

    CHECK(!llvm::verifyModule(*mod1, &llvm::errs()), "mod1 debe pasar verifyModule");
    CHECK(sesion->agregarModulo(std::move(mod1), std::move(ctx1), &error),
          "agregarModulo(mod1) debe tener exito: " << error);

    void* ptrEstadoAntes = sesion->buscar("estado", &error);
    CHECK(ptrEstadoAntes != nullptr, "debe resolver @estado tras mod1: " << error);
    if (ptrEstadoAntes) {
        CHECK(*reinterpret_cast<int64_t*>(ptrEstadoAntes) == 40,
              "@estado debe iniciar en 40");
    }

    // Módulo 2: referencia externamente @estado y @doble, y define void @sumar_doble().
    auto ctx2 = std::make_unique<llvm::LLVMContext>();
    auto mod2 = std::make_unique<llvm::Module>("r2_modulo_2", *ctx2);
    llvm::IRBuilder<> b2(*ctx2);

    llvm::FunctionType* fnDobleTy2 =
        llvm::FunctionType::get(b2.getInt64Ty(), {b2.getInt64Ty()}, false);
    auto* estadoExt = new llvm::GlobalVariable(
        *mod2, b2.getInt64Ty(), /*isConstant=*/false,
        llvm::GlobalValue::ExternalLinkage, /*Initializer=*/nullptr, "estado");
    llvm::Function* fnDobleExt = llvm::Function::Create(
        fnDobleTy2, llvm::Function::ExternalLinkage, "doble", mod2.get());

    llvm::FunctionType* fnVoidTy = llvm::FunctionType::get(b2.getVoidTy(), {}, false);
    llvm::Function* fnSumar = llvm::Function::Create(
        fnVoidTy, llvm::Function::ExternalLinkage, "sumar_doble", mod2.get());
    llvm::BasicBlock* entry2 = llvm::BasicBlock::Create(*ctx2, "entrada", fnSumar);
    b2.SetInsertPoint(entry2);
    llvm::Value* actual = b2.CreateLoad(b2.getInt64Ty(), estadoExt);
    llvm::Value* inc = b2.CreateCall(fnDobleExt, {b2.getInt64(1)});
    b2.CreateStore(b2.CreateAdd(actual, inc), estadoExt);
    b2.CreateRetVoid();

    CHECK(!llvm::verifyModule(*mod2, &llvm::errs()), "mod2 debe pasar verifyModule");
    CHECK(sesion->agregarModulo(std::move(mod2), std::move(ctx2), &error),
          "agregarModulo(mod2) debe tener exito: " << error);

    error.clear();
    CHECK(sesion->llamarVoid("sumar_doble", &error),
          "llamarVoid(sumar_doble) debe ejecutar correctamente: " << error);

    void* ptrEstadoDespues = sesion->buscar("estado", &error);
    CHECK(ptrEstadoDespues == ptrEstadoAntes,
          "la direccion de @estado debe persistir entre modulos");
    if (ptrEstadoDespues) {
        CHECK(*reinterpret_cast<int64_t*>(ptrEstadoDespues) == 42,
              "@estado debe actualizarse a 42 tras sumar doble(1)");
    }
}

static void prueba_runtime_y_crt() {
    std::string error;
    std::unique_ptr<SesionJit> sesion = SesionJit::crear(&error);
    CHECK(sesion != nullptr, "SesionJit::crear debe tener exito: " << error);
    if (!sesion) return;

    // Creamos una cadena en el runtime desde el host para verificar que el
    // JIT ve exactamente el mismo registro (sin copia sombreada de la DLL).
    LatValor cadenaHost = lat_cadena("r2_jit");
    (void)cadenaHost;
    const size_t cantidadHost = lat_registro_cantidad();
    CHECK(cantidadHost >= 1, "lat_registro_cantidad debe reflejar el bloque asignado");

    auto ctx = std::make_unique<llvm::LLVMContext>();
    auto mod = std::make_unique<llvm::Module>("r2_runtime_crt", *ctx);
    llvm::IRBuilder<> b(*ctx);
    llvm::IntegerType* sizeTTy = b.getIntNTy(static_cast<unsigned>(sizeof(size_t) * 8));

    auto* rtCantidadGlobal = new llvm::GlobalVariable(
        *mod, sizeTTy, false, llvm::GlobalValue::ExternalLinkage,
        llvm::ConstantInt::get(sizeTTy, 0), "rt_cantidad_jit");
    auto* crtAbsGlobal = new llvm::GlobalVariable(
        *mod, b.getInt32Ty(), false, llvm::GlobalValue::ExternalLinkage,
        b.getInt32(0), "crt_abs_jit");

    llvm::FunctionType* fnAbiTy = llvm::FunctionType::get(
        b.getVoidTy(), {sizeTTy, sizeTTy, sizeTTy}, false);
    llvm::Function* fnAbi = llvm::Function::Create(
        fnAbiTy, llvm::Function::ExternalLinkage, "lat_abi_verificar", mod.get());

    llvm::FunctionType* fnCantTy = llvm::FunctionType::get(sizeTTy, {}, false);
    llvm::Function* fnCant = llvm::Function::Create(
        fnCantTy, llvm::Function::ExternalLinkage, "lat_registro_cantidad", mod.get());

    llvm::FunctionType* fnAbsTy =
        llvm::FunctionType::get(b.getInt32Ty(), {b.getInt32Ty()}, false);
    llvm::Function* fnAbs = llvm::Function::Create(
        fnAbsTy, llvm::Function::ExternalLinkage, "abs", mod.get());

    llvm::FunctionType* fnVoidTy = llvm::FunctionType::get(b.getVoidTy(), {}, false);
    llvm::Function* fnProbar = llvm::Function::Create(
        fnVoidTy, llvm::Function::ExternalLinkage, "probar_runtime_y_crt", mod.get());
    llvm::BasicBlock* entry = llvm::BasicBlock::Create(*ctx, "entrada", fnProbar);
    b.SetInsertPoint(entry);
    b.CreateCall(fnAbi, {llvm::ConstantInt::get(sizeTTy, sizeof(LatValor)),
                         llvm::ConstantInt::get(sizeTTy, alignof(LatValor)),
                         llvm::ConstantInt::get(sizeTTy, offsetof(LatValor, tipo))});
    llvm::Value* cantJit = b.CreateCall(fnCant, {});
    b.CreateStore(cantJit, rtCantidadGlobal);
    llvm::Value* absJit = b.CreateCall(fnAbs, {b.getInt32(-42)});
    b.CreateStore(absJit, crtAbsGlobal);
    b.CreateRetVoid();

    CHECK(!llvm::verifyModule(*mod, &llvm::errs()), "mod runtime/crt debe pasar verifyModule");
    CHECK(sesion->agregarModulo(std::move(mod), std::move(ctx), &error),
          "agregarModulo(runtime/crt) debe tener exito: " << error);
    CHECK(sesion->llamarVoid("probar_runtime_y_crt", &error),
          "llamarVoid(probar_runtime_y_crt) debe ejecutarse: " << error);

    void* ptrCant = sesion->buscar("rt_cantidad_jit", &error);
    CHECK(ptrCant != nullptr, "debe resolver rt_cantidad_jit: " << error);
    if (ptrCant) {
        CHECK(*reinterpret_cast<size_t*>(ptrCant) == cantidadHost,
              "el JIT debe compartir el registro del runtime del proceso");
    }

    void* ptrAbs = sesion->buscar("crt_abs_jit", &error);
    CHECK(ptrAbs != nullptr, "debe resolver crt_abs_jit: " << error);
    if (ptrAbs) {
        CHECK(*reinterpret_cast<int32_t*>(ptrAbs) == 42,
              "abs(-42) de la CRT debe resolver y devolver 42");
    }

    lat_liberar_todo();
}

static void prueba_errores_controlados() {
    std::string error;
    std::unique_ptr<SesionJit> sesion = SesionJit::crear(&error);
    CHECK(sesion != nullptr, "SesionJit::crear debe tener exito: " << error);
    if (!sesion) return;

    error.clear();
    CHECK(!sesion->agregarModulo(nullptr, nullptr, &error),
          "agregarModulo nulo debe devolver false");
    CHECK(!error.empty(), "agregarModulo nulo debe describir el error");

    error.clear();
    CHECK(sesion->buscar("simbolo_inexistente_r2", &error) == nullptr,
          "buscar de simbolo inexistente debe devolver nullptr");
    CHECK(!error.empty(), "buscar fallido debe describir el error");

    error.clear();
    CHECK(!sesion->llamarVoid("simbolo_inexistente_r2", &error),
          "llamarVoid de simbolo inexistente debe devolver false");
    CHECK(!error.empty(), "llamarVoid fallido debe describir el error");
}

int main() {
    prueba_modulos_incrementales_y_persistencia();
    prueba_runtime_y_crt();
    prueba_errores_controlados();

    std::cout << "test_sesion_jit: " << g_checks << " comprobaciones, "
              << g_fallos << " fallos\n";
    return g_fallos == 0 ? 0 : 1;
}
