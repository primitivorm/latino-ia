// runtime_abi_llvm.cpp — ver runtime_abi_llvm.h

#include "runtime_abi_llvm.h"

#include <cstdlib>
#include <iostream>
#include <vector>

#include <llvm/IR/Constants.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Intrinsics.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IRReader/IRReader.h>
#include <llvm/Support/SourceMgr.h>

namespace {

// Primer sitio de llamada no intrínseco dentro de lat_abi_probe_setjmp: es la
// invocación real al setjmp del CRT, con la aridad/formas que Clang clasificó.
const llvm::CallBase* llamadaProbeSetjmp(const llvm::Module& modulo) {
    const llvm::Function* probe = modulo.getFunction("lat_abi_probe_setjmp");
    if (!probe) return nullptr;

    for (const llvm::BasicBlock& bloque : *probe) {
        for (const llvm::Instruction& instruccion : bloque) {
            const auto* llamada = llvm::dyn_cast<llvm::CallBase>(&instruccion);
            if (!llamada) continue;
            const llvm::Function* funcion = llamada->getCalledFunction();
            if (funcion && !funcion->isIntrinsic()) return llamada;
        }
    }
    return nullptr;
}

}  // namespace

RuntimeAbiLLVM::RuntimeAbiLLVM(llvm::LLVMContext& contexto, const std::string& rutaRuntimeAbiLl) {
    llvm::SMDiagnostic error;
    modulo_ = llvm::parseIRFile(rutaRuntimeAbiLl, error, contexto);
    if (!modulo_) {
        std::cerr << "Error: no se pudo importar el ABI del runtime desde '"
                  << rutaRuntimeAbiLl << "':\n";
        error.print("runtime_abi_llvm", llvm::errs());
        std::cerr << "(¿se generó generated/runtime_abi.ll? ver Fase L2 de "
                     "input/PLAN_LLVM.md)\n";
        std::exit(1);
    }
}

RuntimeAbiLLVM::~RuntimeAbiLLVM() = default;

llvm::StructType* RuntimeAbiLLVM::tipoLatValor() const {
    return llvm::StructType::getTypeByName(modulo_->getContext(), "struct.LatValor");
}

llvm::Function* RuntimeAbiLLVM::declararSetjmp(llvm::Module& destino) const {
    const llvm::CallBase* llamada = llamadaProbeSetjmp(*modulo_);
    if (!llamada) return nullptr;
    const llvm::Function* funcion = llamada->getCalledFunction();
    if (!funcion) return nullptr;
    return declarar(destino, funcion->getName().str());
}

llvm::Value* RuntimeAbiLLVM::emitirSetjmp(llvm::IRBuilderBase& builder,
                                          llvm::Module& destino,
                                          llvm::Value* buffer) const {
    const llvm::CallBase* probe = llamadaProbeSetjmp(*modulo_);
    if (!probe || probe->arg_size() == 0) return nullptr;

    llvm::Function* fnSetjmp = declararSetjmp(destino);
    if (!fnSetjmp) return nullptr;
    llvm::FunctionType* tipoDestino = fnSetjmp->getFunctionType();
    if (tipoDestino->getNumParams() != probe->arg_size()) return nullptr;

    // El primer argumento siempre es el estado a guardar; el resto lo dicta el
    // CRT (dirección de marco en MSVC, máscara de señales en glibc, ninguno
    // en macOS) y se reproduce a partir del probe.
    std::vector<llvm::Value*> argumentos{buffer};
    for (unsigned i = 1; i < probe->arg_size(); ++i) {
        const llvm::Value* operando = probe->getArgOperand(i);
        llvm::Type* tipo = tipoDestino->getParamType(i);

        if (const auto* entero = llvm::dyn_cast<llvm::ConstantInt>(operando)) {
            argumentos.push_back(llvm::ConstantInt::get(tipo, entero->getValue()));
            continue;
        }
        if (llvm::isa<llvm::ConstantPointerNull>(operando)) {
            argumentos.push_back(
                llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(tipo)));
            continue;
        }
        const auto* llamada = llvm::dyn_cast<llvm::CallBase>(operando);
        const llvm::Function* funcion = llamada ? llamada->getCalledFunction() : nullptr;
        if (funcion && funcion->getIntrinsicID() == llvm::Intrinsic::frameaddress) {
            // La dirección debe ser la del marco que ejecuta setjmp, no la del
            // probe: se materializa en el punto de inserción actual.
            llvm::Function* fnMarco = llvm::Intrinsic::getDeclaration(
                &destino, llvm::Intrinsic::frameaddress, {tipo});
            argumentos.push_back(builder.CreateCall(fnMarco, {builder.getInt32(0)}));
            continue;
        }

        // Forma desconocida: no se inventan argumentos (mejor fallar que
        // emitir un módulo inválido o con semántica incorrecta).
        return nullptr;
    }

    return builder.CreateCall(fnSetjmp, argumentos, "excepcion_setjmp");
}

llvm::Function* RuntimeAbiLLVM::declarar(llvm::Module& destino, const std::string& nombre) const {
    llvm::Function* origen = modulo_->getFunction(nombre);
    if (!origen) return nullptr;

    // En SysV x86-64, LatValor (16 bytes) se devuelve y se pasa por valor;
    // el generador usa deliberadamente la convención indirecta uniforme del
    // runtime Windows (celda de salida + punteros). Un wrapper local adapta
    // ambos ABI sin cambiar todos los puntos de llamada del generador.
    auto esLatValorSysV = [](llvm::Type* tipo) {
        if (!tipo->isStructTy()) return false;
        auto* estructura = llvm::cast<llvm::StructType>(tipo);
        return estructura->getNumElements() == 2 &&
               estructura->getElementType(0)->isIntegerTy(32) &&
               estructura->getElementType(1)->isIntegerTy(64);
    };
    llvm::StructType* latValor = tipoLatValor();
    bool retornoPorValor = esLatValorSysV(origen->getReturnType()) && !origen->isVarArg();
    const auto& parametrosOrigen = origen->getFunctionType()->params();
    bool tieneParametroLatValor = false;
    for (size_t i = 0; i < parametrosOrigen.size(); ++i) {
        bool parLatValor = parametrosOrigen[i]->isIntegerTy(32) && i + 1 < parametrosOrigen.size() &&
                           parametrosOrigen[i + 1]->isIntegerTy(64);
        if (esLatValorSysV(parametrosOrigen[i]) || parLatValor) {
            tieneParametroLatValor = true;
            if (parLatValor) ++i;
        }
    }
    bool necesitaWrapper = !origen->isVarArg() && (retornoPorValor || tieneParametroLatValor);
    if (necesitaWrapper) {
          auto* abiLatValor = retornoPorValor
                          ? llvm::cast<llvm::StructType>(origen->getReturnType())
                          : llvm::StructType::get(
                              latValor->getContext(),
                              {llvm::Type::getInt32Ty(latValor->getContext()),
                               llvm::Type::getInt64Ty(latValor->getContext())});
        std::string nombreWrapper = "__latino_abi_" + nombre;
        if (llvm::Function* existente = destino.getFunction(nombreWrapper)) return existente;

        llvm::PointerType* punteroLatValor = llvm::PointerType::get(latValor->getContext(), 0);
        std::vector<llvm::Type*> parametros;
        if (retornoPorValor) parametros.push_back(punteroLatValor);
        for (size_t i = 0; i < parametrosOrigen.size(); ++i) {
            llvm::Type* parametro = parametrosOrigen[i];
            bool parLatValor = parametro->isIntegerTy(32) && i + 1 < parametrosOrigen.size() &&
                               parametrosOrigen[i + 1]->isIntegerTy(64);
            if (esLatValorSysV(parametro) || parLatValor) {
                parametros.push_back(punteroLatValor);
                if (parLatValor) ++i;
            } else {
                parametros.push_back(parametro);
            }
        }

        llvm::Type* retornoWrapper = retornoPorValor
                                         ? llvm::Type::getVoidTy(latValor->getContext())
                                         : origen->getReturnType();
        auto* tipoWrapper = llvm::FunctionType::get(retornoWrapper, parametros, false);
        llvm::Function* wrapper = llvm::Function::Create(
            tipoWrapper, llvm::Function::InternalLinkage, nombreWrapper, destino);
        llvm::Function* real = llvm::Function::Create(
            origen->getFunctionType(), llvm::Function::ExternalLinkage, nombre, destino);
        real->setAttributes(origen->getAttributes());
        real->setCallingConv(origen->getCallingConv());

        llvm::BasicBlock* entrada = llvm::BasicBlock::Create(latValor->getContext(), "entrada", wrapper);
        llvm::IRBuilder<> builder(entrada);
        auto argumentosWrapper = wrapper->arg_begin();
        llvm::Value* salida = retornoPorValor ? &*argumentosWrapper++ : nullptr;
        std::vector<llvm::Value*> argumentosReales;
        for (size_t i = 0; i < parametrosOrigen.size(); ++i) {
            llvm::Type* parametro = parametrosOrigen[i];
            bool parLatValor = parametro->isIntegerTy(32) && i + 1 < parametrosOrigen.size() &&
                               parametrosOrigen[i + 1]->isIntegerTy(64);
            if (esLatValorSysV(parametro)) {
                llvm::Value* argumento = &*argumentosWrapper++;
                argumentosReales.push_back(builder.CreateLoad(parametro, argumento));
            } else if (parLatValor) {
                llvm::Value* argumento = &*argumentosWrapper++;
                llvm::Value* valor = builder.CreateLoad(abiLatValor, argumento);
                argumentosReales.push_back(builder.CreateExtractValue(valor, 0));
                argumentosReales.push_back(builder.CreateExtractValue(valor, 1));
                ++i;
            } else {
                argumentosReales.push_back(&*argumentosWrapper++);
            }
        }
        llvm::Value* resultado = builder.CreateCall(real, argumentosReales);
        if (retornoPorValor) {
            builder.CreateStore(resultado, salida);
            builder.CreateRetVoid();
        } else if (origen->getReturnType()->isVoidTy()) {
            builder.CreateRetVoid();
        } else {
            builder.CreateRet(resultado);
        }
        return wrapper;
    }

    if (llvm::Function* existente = destino.getFunction(nombre)) return existente;

    llvm::Function* declarada = llvm::Function::Create(
        origen->getFunctionType(), llvm::Function::ExternalLinkage, nombre, destino);
    // Copiar los atributos (incluido 'sret' en el retorno indirecto de
    // LatValor por valor) tal como los clasificó Clang — no son parte del
    // FunctionType y hay que preservarlos explícitamente.
    declarada->setAttributes(origen->getAttributes());
    declarada->setCallingConv(origen->getCallingConv());
    return declarada;
}
