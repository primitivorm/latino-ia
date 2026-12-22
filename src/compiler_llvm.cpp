// compiler_llvm.cpp — ver compiler_llvm.h
//
// Verificado contra LLVM 18.1.6 real (vcpkg, x64-windows-release, ver Fase
// L1 de input/PLAN_LLVM.md): el uso de punteros opacos (PointerType::get)
// en vez de getInt8PtrTy() compiló sin cambios.

#include "compiler_llvm.h"

#include <functional>

#include <llvm/IR/Attributes.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DataLayout.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/IR/Verifier.h>
#include <llvm/Support/raw_ostream.h>

#include "config.h"
#include "fn_binaria.h"
#include "librerias_nativas.h"
#include "recolector_variables.h"

extern "C" {
// Solo se usa el enum LatTipo (LAT_NUMERO, ...) -- los mismos valores que ya
// usa el runtime real, en vez de re-derivarlos a mano (mismo principio que
// la Decisión 2 del plan para el layout de LatValor: una sola fuente de
// verdad).
#include "latino.h"
}

namespace {

// PLAN_HILOS: offset del campo 'args' dentro de struct LatHiloArgs (fn:
// puntero, nargs: i64, args: puntero), derivado del mismo DataLayout que
// RuntimeAbiLLVM usa para LatValor (no asumimos packaging de C).
static unsigned latHiloArgsOffsetArgs(const llvm::DataLayout& dl, llvm::LLVMContext& ctx) {
    auto* structTy = llvm::StructType::get(
        ctx, {llvm::PointerType::get(ctx, 0), llvm::Type::getInt64Ty(ctx),
              llvm::PointerType::get(ctx, 0)});
    return static_cast<unsigned>(dl.getStructLayout(structTy)->getElementOffset(2));
}

// Ninguno no debe llegar aquí (genAsignacion filtra ese caso antes); el resto
// de los valores de TipoAnotado tiene un LatTipo de runtime correspondiente.
int tipoAnotadoALatTipo(TipoAnotado t) {
    switch (t) {
        case TipoAnotado::Numero:  return LAT_NUMERO;
        case TipoAnotado::Cadena:  return LAT_CADENA;
        case TipoAnotado::Logico:  return LAT_LOGICO;
        case TipoAnotado::Lista:   return LAT_LISTA;
        case TipoAnotado::Dic:     return LAT_DICCIONARIO;
        case TipoAnotado::Nulo:    return LAT_NULO;
        case TipoAnotado::Objeto:  return LAT_OBJETO;
        case TipoAnotado::Arreglo: return LAT_ARREGLO;
        default: return LAT_NULO;
    }
}

// PLAN_FFI.md (F6): tipo LLVM real de un TipoFFI, para la firma nativa que
// declararExterno registra en el módulo destino y para el load/convert de
// cada argumento/retorno -- equivalente a compiler.cpp::tipoFFIaC, pero
// devolviendo un llvm::Type* en vez de un nombre C. Con punteros opacos
// (LLVM 18), tanto "cadena" como "puntero" son el mismo PointerType::get,
// sin distinción de tipo apuntado.
llvm::Type* tipoLLVMdeFFI(TipoFFI t, llvm::LLVMContext& ctx) {
    switch (t) {
        case TipoFFI::Numero:    return llvm::Type::getDoubleTy(ctx);
        case TipoFFI::Real32:    return llvm::Type::getFloatTy(ctx);
        case TipoFFI::Logico:    return llvm::Type::getInt32Ty(ctx);
        case TipoFFI::Cadena:    return llvm::PointerType::get(ctx, 0);
        case TipoFFI::Nulo:      return llvm::Type::getVoidTy(ctx);
        case TipoFFI::Entero8:   return llvm::Type::getInt8Ty(ctx);
        case TipoFFI::Entero16:  return llvm::Type::getInt16Ty(ctx);
        case TipoFFI::Entero32:  return llvm::Type::getInt32Ty(ctx);
        case TipoFFI::Entero64:  return llvm::Type::getInt64Ty(ctx);
        case TipoFFI::Natural8:  return llvm::Type::getInt8Ty(ctx);
        case TipoFFI::Natural16: return llvm::Type::getInt16Ty(ctx);
        case TipoFFI::Natural32: return llvm::Type::getInt32Ty(ctx);
        case TipoFFI::Natural64: return llvm::Type::getInt64Ty(ctx);
        case TipoFFI::Puntero:   return llvm::PointerType::get(ctx, 0);
    }
    return llvm::Type::getVoidTy(ctx);
}

// PLAN_FFI.md (F6): LatTipo que le corresponde a un TipoFFI para
// lat_ffi_verificar_tipo -- equivalente a compiler.cpp::tipoFFIaLatTipo (los
// ocho anchos de entero/natural comparten LAT_NUMERO; el ancho exacto se
// aplica al convertir el double crudo, no en esta verificación).
int tipoFFIaLatTipo(TipoFFI t) {
    switch (t) {
        case TipoFFI::Logico:  return LAT_LOGICO;
        case TipoFFI::Cadena:  return LAT_CADENA;
        case TipoFFI::Puntero: return LAT_PUNTERO;
        case TipoFFI::Nulo:    return LAT_NULO;
        default:               return LAT_NUMERO;  // numero + entero*/natural*
    }
}

// PLAN_FFI.md (F6): true para los cuatro anchos "natural" (sin signo) --
// distingue fptoui/uitofp de fptosi/sitofp al convertir contra el storage
// double de LAT_NUMERO.
bool esTipoFFINatural(TipoFFI t) {
    return t == TipoFFI::Natural8 || t == TipoFFI::Natural16 || t == TipoFFI::Natural32 ||
           t == TipoFFI::Natural64;
}

llvm::Value* empaquetarLatValores(const std::vector<llvm::Value*>& valores,
                                  llvm::IRBuilder<>& builder, llvm::StructType* tipoLatValor) {
    llvm::Value* arreglo = builder.CreateAlloca(
        tipoLatValor, builder.getInt64(valores.empty() ? 1 : valores.size()), "args_latino");
    for (size_t i = 0; i < valores.size(); ++i) {
        llvm::Value* destino = builder.CreateGEP(tipoLatValor, arreglo, builder.getInt64(i), "arg_latino");
        builder.CreateStore(builder.CreateLoad(tipoLatValor, valores[i]), destino);
    }
    return arreglo;
}

}  // namespace

GeneradorLLVM::GeneradorLLVM()
    : contexto_(std::make_unique<llvm::LLVMContext>()),
      abi_(std::make_unique<RuntimeAbiLLVM>(*contexto_, LATINO_RUNTIME_ABI_LL)) {}

GeneradorLLVM::~GeneradorLLVM() = default;

llvm::Value* GeneradorLLVM::genExpr(Expresion& expr, llvm::IRBuilder<>& builder,
                                     llvm::Module& modulo,
                                     const std::unordered_map<std::string, llvm::Value*>& variables) {
    llvm::StructType* tipoLatValor = abi_->tipoLatValor();

    if (auto* n = dynamic_cast<LitNumero*>(&expr)) {
        llvm::Function* fn = abi_->declarar(modulo, "lat_numero");
        llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "lit_numero");
        builder.CreateCall(fn, {celda, llvm::ConstantFP::get(builder.getDoubleTy(), n->valor)});
        return celda;
    }
    if (auto* n = dynamic_cast<LitCadena*>(&expr)) {
        llvm::Function* fn = abi_->declarar(modulo, "lat_cadena");
        llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "lit_cadena");
        llvm::Value* datos =
            builder.CreateGlobalStringPtr(n->valor, "lit_cadena_datos", /*AddressSpace=*/0, &modulo);
        builder.CreateCall(fn, {celda, datos});
        return celda;
    }
    if (auto* n = dynamic_cast<LitLogico*>(&expr)) {
        llvm::Function* fn = abi_->declarar(modulo, "lat_logico");
        llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "lit_logico");
        builder.CreateCall(fn, {celda, builder.getInt32(n->valor ? 1 : 0)});
        return celda;
    }
    if (dynamic_cast<LitNulo*>(&expr)) {
        llvm::Function* fn = abi_->declarar(modulo, "lat_nulo");
        llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "lit_nulo");
        builder.CreateCall(fn, {celda});
        return celda;
    }
    if (auto* n = dynamic_cast<Identificador*>(&expr)) {
        // Un nombre de enumerador usado como valor se reduce a la cadena con
        // su nombre (p.ej. argumento de enum.valores(DiasDeLaSemana)).
        if (enumeradores_.count(n->nombre)) {
            llvm::Function* fnCadena = abi_->declarar(modulo, "lat_cadena");
            llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "enum_nombre");
            llvm::Value* datos = builder.CreateGlobalStringPtr(n->nombre, "enum_nombre_datos",
                                                             /*AddressSpace=*/0, &modulo);
            builder.CreateCall(fnCadena, {celda, datos});
            return celda;
        }
        auto it = variables.find(n->nombre);
        if (it != variables.end()) return it->second;
        auto itFn = funciones_.find(n->nombre);
        if (itFn != funciones_.end()) {
            llvm::Function* fnNueva = abi_->declarar(modulo, "lat_funcion_nueva_llvm");
            llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "fn_ident");
            // Usar un wrapper con firma (sret, nargs, args) -- compatible con
            // LatFnLLVM -- para que la función de usuario pueda llamarse vía
            // lat_llamar_funcion_llvm_args / lat_obj_llamar_metodo_llvm_args
            // cuando se pasa como valor (almacenada en diccionarios, listas,
            // variables, etc.). Las funciones anónimas YA tienen esta firma
            // nativa; solo las de usuario necesitan el wrapper.
            llvm::Function* fnWrapper = obtenerWrapperFuncion(n->nombre, itFn->second, modulo);
            builder.CreateCall(fnNueva, {celda, fnWrapper});
            return celda;
        }
        return nullptr;
    }
    if (dynamic_cast<VarArgs*>(&expr)) {
        // "..." dentro de [...] -- ver ListaLiteral más abajo y el
        // comentario de VarArgs en compiler_llvm.h. La celda del parámetro
        // variádico la declara la Fase L6; aquí solo se busca por el mismo
        // nombre que usa GeneradorC ("lat_resto").
        auto it = variables.find("lat_resto");
        return it == variables.end() ? nullptr : it->second;
    }
    if (auto* n = dynamic_cast<Binaria*>(&expr)) {
        const char* fn = fnBinaria(n->op);
        if (!fn) return nullptr;
        llvm::Value* izq = genExpr(*n->izq, builder, modulo, variables);
        llvm::Value* der = genExpr(*n->der, builder, modulo, variables);
        if (!izq || !der) return nullptr;
        llvm::Function* fnRt = abi_->declarar(modulo, fn);
        llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "bin");
        builder.CreateCall(fnRt, {celda, izq, der});
        return celda;
    }
    if (auto* n = dynamic_cast<Unaria*>(&expr)) {
        llvm::Value* operando = genExpr(*n->operando, builder, modulo, variables);
        if (!operando) return nullptr;
        llvm::Function* fn = abi_->declarar(modulo, "lat_negar");
        llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "neg");
        builder.CreateCall(fn, {celda, operando});
        return celda;
    }
    if (auto* n = dynamic_cast<PostOperador*>(&expr)) {
        // i++ / i--  ->  (v_i = lat_sumar(v_i, lat_numero(1))): a diferencia
        // de un Binaria, el destino de la escritura (la celda de 'operando')
        // es también uno de los operandos de lectura -- no se puede pasar
        // esa misma celda como 'sret' de la llamada (aliasing entre el
        // puntero de salida y uno de los de entrada). Se calcula en una
        // celda temporal, igual que el temporal oculto que ya usa C para el
        // valor de retorno de la llamada antes de la asignación, y luego se
        // copia (load+store, no una llamada) a la celda de la variable.
        llvm::Value* celdaVar = genExpr(*n->operando, builder, modulo, variables);
        if (!celdaVar) return nullptr;
        const char* fn = (n->op == "++") ? "lat_sumar" : "lat_restar";
        llvm::Function* fnRt = abi_->declarar(modulo, fn);
        llvm::Function* fnNumero = abi_->declarar(modulo, "lat_numero");
        llvm::Value* uno = builder.CreateAlloca(tipoLatValor, nullptr, "post_uno");
        builder.CreateCall(fnNumero, {uno, llvm::ConstantFP::get(builder.getDoubleTy(), 1.0)});
        llvm::Value* temp = builder.CreateAlloca(tipoLatValor, nullptr, "post_tmp");
        builder.CreateCall(fnRt, {temp, celdaVar, uno});
        builder.CreateStore(builder.CreateLoad(tipoLatValor, temp), celdaVar);
        return celdaVar;
    }
    if (auto* n = dynamic_cast<Ternaria*>(&expr)) {
        // (cond) ? siCierto : siFalso -- debe evaluar un solo lado (como el
        // ?: de C que emite GeneradorC), así que se traduce con basic blocks
        // reales en vez de evaluar ambos lados y elegir. La celda de
        // resultado es compartida por ambas ramas (nunca se hace un load de
        // struct por registro para "unificar" el valor -- ver la
        // representación uniforme por puntero de la Fase L3).
        llvm::Value* condCelda = genExpr(*n->condicion, builder, modulo, variables);
        if (!condCelda) return nullptr;
        llvm::Value* cond = genEsVerdadero(condCelda, builder, modulo);

        llvm::Value* resultado = builder.CreateAlloca(tipoLatValor, nullptr, "tern");
        llvm::Function* fnActual = builder.GetInsertBlock()->getParent();
        llvm::BasicBlock* bloqueCierto =
            llvm::BasicBlock::Create(*contexto_, "tern_cierto", fnActual);
        llvm::BasicBlock* bloqueFalso =
            llvm::BasicBlock::Create(*contexto_, "tern_falso", fnActual);
        llvm::BasicBlock* bloqueFin = llvm::BasicBlock::Create(*contexto_, "tern_fin", fnActual);
        builder.CreateCondBr(cond, bloqueCierto, bloqueFalso);

        builder.SetInsertPoint(bloqueCierto);
        llvm::Value* celdaCierto = genExpr(*n->siCierto, builder, modulo, variables);
        if (!celdaCierto) return nullptr;
        builder.CreateStore(builder.CreateLoad(tipoLatValor, celdaCierto), resultado);
        builder.CreateBr(bloqueFin);

        builder.SetInsertPoint(bloqueFalso);
        llvm::Value* celdaFalso = genExpr(*n->siFalso, builder, modulo, variables);
        if (!celdaFalso) return nullptr;
        builder.CreateStore(builder.CreateLoad(tipoLatValor, celdaFalso), resultado);
        builder.CreateBr(bloqueFin);

        builder.SetInsertPoint(bloqueFin);
        return resultado;
    }
    if (auto* n = dynamic_cast<AccesoIndice*>(&expr)) {
        llvm::Value* objeto = genExpr(*n->objeto, builder, modulo, variables);
        llvm::Value* indice = genExpr(*n->indice, builder, modulo, variables);
        if (!objeto || !indice) return nullptr;
        llvm::Function* fn = abi_->declarar(modulo, "lat_obtener_indice");
        llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "idx");
        builder.CreateCall(fn, {celda, objeto, indice});
        return celda;
    }
    if (auto* n = dynamic_cast<AccesoMiembro*>(&expr)) {
        // Acceso a miembro de un enumerador: DiasDeLaSemana.Lunes
        if (auto* obj = dynamic_cast<Identificador*>(n->objeto.get()))
            if (enumeradores_.count(obj->nombre)) {
                llvm::Function* fn = abi_->declarar(modulo, "lat_enum_obtener");
                llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "enum_miembro");
                llvm::Value* strTipo = builder.CreateGlobalStringPtr(obj->nombre, "enum_tipo_datos",
                                                                   /*AddressSpace=*/0, &modulo);
                llvm::Value* strMiembro = builder.CreateGlobalStringPtr(n->miembro, "enum_miembro_datos",
                                                                        /*AddressSpace=*/0, &modulo);
                builder.CreateCall(fn, {celda, strTipo, strMiembro});
                return celda;
            }
        llvm::Value* objeto = genExpr(*n->objeto, builder, modulo, variables);
        if (!objeto) return nullptr;
        llvm::Function* fnCadena = abi_->declarar(modulo, "lat_cadena");
        llvm::Value* clave = builder.CreateAlloca(tipoLatValor, nullptr, "miembro_clave");
        llvm::Value* datos =
            builder.CreateGlobalStringPtr(n->miembro, "miembro_nombre", /*AddressSpace=*/0, &modulo);
        builder.CreateCall(fnCadena, {clave, datos});
        llvm::Function* fn = abi_->declarar(modulo, "lat_obtener_miembro");
        llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "miembro");
        builder.CreateCall(fn, {celda, objeto, clave});
        return celda;
    }
    if (auto* n = dynamic_cast<ListaLiteral*>(&expr)) {
        // "[...]" significa la lista de argumentos variádicos (lat_resto),
        // no una lista que la contiene -- igual que GeneradorC::genExpr.
        if (n->elementos.size() == 1 && dynamic_cast<VarArgs*>(n->elementos[0].get()))
            return genExpr(*n->elementos[0], builder, modulo, variables);
        llvm::Function* fn = abi_->declarar(modulo, "lat_lista_de_args");
        llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "lista_lit");
        std::vector<llvm::Value*> valores;
        for (auto& el : n->elementos) {
            llvm::Value* v = genExpr(*el, builder, modulo, variables);
            if (!v) return nullptr;
            valores.push_back(v);
        }
        llvm::Value* arreglo = empaquetarLatValores(valores, builder, tipoLatValor);
        builder.CreateCall(fn, {celda, builder.getInt64(valores.size()), arreglo});
        return celda;
    }
    if (auto* n = dynamic_cast<FuncionAnonima*>(&expr)) {
        auto it = funcionesAnonimas_.find(n);
        if (it == funcionesAnonimas_.end()) return nullptr;
        llvm::Function* fn = abi_->declarar(modulo, "lat_funcion_nueva_llvm");
        if (!fn) return nullptr;
        llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "funcion_anonima");
        builder.CreateCall(fn, {celda, it->second});
        return celda;
    }
    if (auto* n = dynamic_cast<Llamada*>(&expr)) {
        auto llamarFuncionDinamica = [&]() -> llvm::Value* {
            llvm::Value* funcion = genExpr(*n->destino, builder, modulo, variables);
            if (!funcion) return nullptr;
            std::vector<llvm::Value*> valores;
            for (auto& argumento : n->argumentos) {
                llvm::Value* valor = genExpr(*argumento, builder, modulo, variables);
                if (!valor) return nullptr;
                valores.push_back(valor);
            }
            llvm::Value* arreglo = empaquetarLatValores(valores, builder, tipoLatValor);
            llvm::Function* fn = abi_->declarar(modulo, "lat_llamar_funcion_llvm_args");
            if (!fn) return nullptr;
            llvm::Value* retorno = builder.CreateAlloca(tipoLatValor, nullptr, "funcion_llamada_ret");
            builder.CreateCall(fn, {retorno, funcion, builder.getInt32(static_cast<int>(valores.size())),
                                    arreglo});
            return retorno;
        };
        if (auto* destino = dynamic_cast<Identificador*>(n->destino.get())) {
            const std::string& nombre = destino->nombre;

            if (nombre == "rango") {
                std::vector<llvm::Value*> valores;
                for (auto& argumento : n->argumentos) {
                    llvm::Value* valor = genExpr(*argumento, builder, modulo, variables);
                    if (!valor) return nullptr;
                    valores.push_back(valor);
                }
                llvm::Value* arreglo = empaquetarLatValores(valores, builder, tipoLatValor);
                llvm::Function* fn = abi_->declarar(modulo, "lat_rango");
                if (!fn) return nullptr;
                llvm::Value* retorno = builder.CreateAlloca(tipoLatValor, nullptr, "rango_ret");
                builder.CreateCall(fn, {retorno, builder.getInt64(valores.size()), arreglo});
                return retorno;
            }

            // (Fase L7) Builtins de un solo argumento opcional -- el
            // argumento ausente se completa con lat_nulo(), igual que
            // GeneradorC::genLlamada.
            static const std::unordered_map<std::string, const char*> BUILTINS_UN_ARG = {
                {"escribir", "lat_escribir"}, {"imprimir", "lat_imprimir"},
                {"escribe", "lat_escribir"},  {"poner", "lat_escribir"},
                {"acadena", "lat_acadena"},   {"alogico", "lat_alogico"},
                {"anumero", "lat_anumero"},   {"tipo", "lat_tipo"},
                {"error", "lat_error"},       {"incluir", "lat_incluir"},
            };
            auto itBuiltin = BUILTINS_UN_ARG.find(nombre);
            if (itBuiltin != BUILTINS_UN_ARG.end()) {
                llvm::Value* arg;
                if (!n->argumentos.empty()) {
                    arg = genExpr(*n->argumentos[0], builder, modulo, variables);
                    if (!arg) return nullptr;
                } else {
                    llvm::Function* fnNulo = abi_->declarar(modulo, "lat_nulo");
                    arg = builder.CreateAlloca(tipoLatValor, nullptr, "builtin_arg_nulo");
                    builder.CreateCall(fnNulo, {arg});
                }
                llvm::Function* fn = abi_->declarar(modulo, itBuiltin->second);
                llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "builtin_ret");
                builder.CreateCall(fn, {celda, arg});
                return celda;
            }
            // Builtins sin argumentos.
            if (nombre == "leer" || nombre == "limpiar" || nombre == "tiempo_ns") {
                llvm::Function* fn = abi_->declarar(modulo, "lat_" + nombre);
                llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "builtin_ret");
                builder.CreateCall(fn, {celda});
                return celda;
            }
            // imprimirf(fmt, ...) -- variádica real del runtime, misma
            // firma void que lat_lista_de/lat_dic_de (sret AUSENTE: no hay
            // celda de retorno porque lat_imprimirf devuelve void, a
            // diferencia de todo el resto del runtime). Por eso, a
            // diferencia de cualquier otro builtin de esta lista, esta
            // llamada no produce un valor -- se traduce solo por su efecto
            // (imprimir), igual que en GeneradorC, donde el texto C
            // resultante ("lat_imprimirf(...)") tampoco es una LatValor
            // válida para usar en una expresión anidada (solo aparece hoy
            // como ExprSentencia). Devuelve nullptr como valor -- correcto
            // aquí porque no hay ninguna celda que devolver, no porque el
            // nodo sea "no soportado".
            if (nombre == "imprimirf") {
                llvm::Function* fn = abi_->declarar(modulo, "lat_imprimirf_args");
                std::vector<llvm::Value*> valores;
                for (auto& a : n->argumentos) {
                    llvm::Value* v = genExpr(*a, builder, modulo, variables);
                    if (!v) return nullptr;
                    valores.push_back(v);
                }
                llvm::Value* arreglo = empaquetarLatValores(valores, builder, tipoLatValor);
                builder.CreateCall(fn, {builder.getInt64(valores.size()), arreglo});
                return nullptr;
            }

            // Función de usuario ya declarada (Fase L6).
            auto it = funciones_.find(nombre);
            if (it == funciones_.end()) {
                // PLAN_FFI.md (F6): llamada a una función "externo". La
                // aridad/tipo ya se validaron estáticamente cuando fue
                // posible en el análisis semántico (F4); acá se genera el
                // marshalling real -- paridad con GeneradorC::genLlamada.
                auto itExt = funcionesExternas_.find(nombre);
                if (itExt != funcionesExternas_.end())
                    return genLlamadaExterna(nombre, itExt->second, *n, builder, modulo, variables);
                return llamarFuncionDinamica();
            } else {
                const InfoFuncionUsuario& info = it->second;

                llvm::Value* celdaRet = builder.CreateAlloca(tipoLatValor, nullptr, "llamada_ret");
                std::vector<llvm::Value*> args{celdaRet};

                llvm::Function* fnNulo = abi_->declarar(modulo, "lat_nulo");
                size_t nargs = n->argumentos.size();
                for (size_t i = 0; i < info.numParametros; i++) {
                    llvm::Value* arg;
                    if (i < nargs) {
                        arg = genExpr(*n->argumentos[i], builder, modulo, variables);
                        if (!arg) return nullptr;
                    } else if (i < info.valoresDefecto.size() && info.valoresDefecto[i]) {
                        arg = genExpr(*info.valoresDefecto[i], builder, modulo, variables);
                        if (!arg) return nullptr;
                    } else {
                        arg = builder.CreateAlloca(tipoLatValor, nullptr, "llamada_arg_nulo");
                        builder.CreateCall(fnNulo, {arg});
                    }
                    args.push_back(arg);
                }
                if (info.variadico) {
                    llvm::Function* fnListaDe = abi_->declarar(modulo, "lat_lista_de_args");
                    llvm::Value* resto = builder.CreateAlloca(tipoLatValor, nullptr, "llamada_resto");
                    size_t nResto = (nargs > info.numParametros) ? nargs - info.numParametros : 0;
                    std::vector<llvm::Value*> valoresResto;
                    for (size_t i = info.numParametros; i < nargs; i++) {
                        llvm::Value* v = genExpr(*n->argumentos[i], builder, modulo, variables);
                        if (!v) return nullptr;
                        valoresResto.push_back(v);
                    }
                    llvm::Value* arregloResto = empaquetarLatValores(valoresResto, builder, tipoLatValor);
                    builder.CreateCall(fnListaDe, {resto, builder.getInt64(nResto), arregloResto});
                    args.push_back(resto);
                }
                builder.CreateCall(info.fn, args);
                return celdaRet;
            }
        }

        if (auto* am = dynamic_cast<AccesoMiembro*>(n->destino.get())) {
            // (Fase L7) Llamada de librería: cadena.xxx(args), lista.xxx(args), ...
            if (auto* obj = dynamic_cast<Identificador*>(am->objeto.get())) {
                // enum.valores(Tipo): lista de todos los miembros del enumerador.
                if (obj->nombre == "enum" && am->miembro == "valores") {
                    if (n->argumentos.size() != 1) return nullptr;
                    if (auto* id = dynamic_cast<Identificador*>(n->argumentos[0].get()))
                        if (enumeradores_.count(id->nombre)) {
                            llvm::Function* fn = abi_->declarar(modulo, "lat_enum_valores");
                            llvm::Value* celda =
                                builder.CreateAlloca(tipoLatValor, nullptr, "enum_valores_ret");
                            llvm::Value* strTipo = builder.CreateGlobalStringPtr(
                                id->nombre, "enum_valores_tipo_datos",
                                /*AddressSpace=*/0, &modulo);
                            builder.CreateCall(fn, {celda, strTipo});
                            return celda;
                        }
                    return nullptr;
                }

                const std::string lib = nombreCanonicoLibreria(obj->nombre);
                if (!lib.empty()) {
                    const std::string& fn = am->miembro;

                    // cadena.formato es variádica (primer arg = fmt, resto = valores).
                    if (lib == "cadena" && fn == "formato") {
                        llvm::Function* fnRt = abi_->declarar(modulo, "lat_cadena_formato_args");
                        llvm::Value* celda =
                            builder.CreateAlloca(tipoLatValor, nullptr, "cadena_formato");
                        std::vector<llvm::Value*> valores;
                        for (auto& a : n->argumentos) {
                            llvm::Value* v = genExpr(*a, builder, modulo, variables);
                            if (!v) return nullptr;
                            valores.push_back(v);
                        }
                        llvm::Value* arreglo = empaquetarLatValores(valores, builder, tipoLatValor);
                        builder.CreateCall(fnRt, {celda, builder.getInt64(valores.size()), arreglo});
                        return celda;
                    }

                    // Hallazgo de la auditoría de PLAN_LIBS.md: paquete.llamar(modulo,
                    // nombre, nargs, arg0, ...) es la única función de librería cuyo
                    // tercer parámetro fijo NO es un LatValor real en C --
                    // lat_paquete_llamar(LatValor, LatValor, int nargs, ...) recibe
                    // "nargs" como un i32 crudo, escrito por el usuario en el sitio de
                    // llamada (no derivado de contar argumentos, a diferencia de
                    // cadena.formato arriba). Se extrae el valor real con GEP+load
                    // sobre %struct.LatValor (mismo patrón que PLAN_FFI.md F6) en vez
                    // de pasar el argumento como puntero a celda -- nunca funcionó
                    // llamado así, solo "milib.fn(args)" (que pasa por
                    // lat_obj_llamar_metodo con su propio nargs literal) funcionaba.
                    if (lib == "paquete" && fn == "llamar" && n->argumentos.size() >= 3) {
                        llvm::Function* fnRt = abi_->declarar(modulo, "lat_paquete_llamar_args");
                        if (!fnRt) return nullptr;
                        llvm::Value* celda =
                            builder.CreateAlloca(tipoLatValor, nullptr, "paquete_llamar_ret");
                        llvm::Value* vModulo = genExpr(*n->argumentos[0], builder, modulo, variables);
                        llvm::Value* vNombre = genExpr(*n->argumentos[1], builder, modulo, variables);
                        llvm::Value* vNargs = genExpr(*n->argumentos[2], builder, modulo, variables);
                        if (!vModulo || !vNombre || !vNargs) return nullptr;
                        llvm::Value* comoNargs =
                            builder.CreateStructGEP(tipoLatValor, vNargs, 1, "paquete_nargs_como");
                        llvm::Value* nargsDouble =
                            builder.CreateLoad(builder.getDoubleTy(), comoNargs, "paquete_nargs_double");
                        llvm::Value* nargsInt =
                            builder.CreateFPToSI(nargsDouble, builder.getInt32Ty(), "paquete_nargs_i32");
                        std::vector<llvm::Value*> valores;
                        for (size_t i = 3; i < n->argumentos.size(); i++) {
                            llvm::Value* v = genExpr(*n->argumentos[i], builder, modulo, variables);
                            if (!v) return nullptr;
                            valores.push_back(v);
                        }
                        llvm::Value* arreglo = empaquetarLatValores(valores, builder, tipoLatValor);
                        builder.CreateCall(fnRt, {celda, vModulo, vNombre, nargsInt, arreglo});
                        return celda;
                    }

                    // Resto de funciones de librería: args fijos.
                    llvm::Function* fnRt = abi_->declarar(modulo, "lat_" + lib + "_" + fn);
                    if (!fnRt) return nullptr;
                    llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "lib_ret");
                    std::vector<llvm::Value*> args{celda};
                    for (auto& a : n->argumentos) {
                        llvm::Value* v = genExpr(*a, builder, modulo, variables);
                        if (!v) return nullptr;
                        args.push_back(v);
                    }
                    builder.CreateCall(fnRt, args);
                    return celda;
                }

                // (Fase L8) Método estático: NombreClase.metodo(args...) /
                // NombreEstructura.metodo(args...) -- se resuelve en tiempo
                // de compilación si 'obj->nombre' nombra una clase/
                // estructura conocida con un método estático de ese nombre,
                // recorriendo la cadena de herencia hacia arriba para una
                // clase (mismo algoritmo que GeneradorC::genLlamada). A
                // diferencia del despacho dinámico de más abajo, no hay
                // celda "este": el array de argumentos empieza directamente
                // en el primer argumento real.
                std::string tipoDeclarante;
                MetodoDef* metodoEstatico = nullptr;
                {
                    auto itC = clases_.find(obj->nombre);
                    for (ClaseDef* t = (itC != clases_.end()) ? itC->second : nullptr; t;) {
                        bool encontrado = false;
                        for (MetodoDef& m : t->metodos) {
                            if (m.nombre == am->miembro && m.esEstatico) {
                                metodoEstatico = &m;
                                encontrado = true;
                                break;
                            }
                        }
                        if (encontrado) {
                            tipoDeclarante = t->nombre;
                            break;
                        }
                        if (t->padre.empty()) break;
                        auto itPadre = clases_.find(t->padre);
                        t = (itPadre != clases_.end()) ? itPadre->second : nullptr;
                    }
                    if (tipoDeclarante.empty()) {
                        auto itE = estructuras_.find(obj->nombre);
                        if (itE != estructuras_.end()) {
                            for (MetodoDef& m : itE->second->metodos) {
                                if (m.nombre == am->miembro && m.esEstatico) {
                                    metodoEstatico = &m;
                                    tipoDeclarante = itE->second->nombre;
                                    break;
                                }
                            }
                        }
                    }
                }
                if (metodoEstatico) {
                    llvm::Function* fnMetodo = declararMetodo(tipoDeclarante, *metodoEstatico, modulo);
                    size_t nargs = n->argumentos.size();
                    size_t nParams = metodoEstatico->parametros.size();
                    if (nParams < nargs) nParams = nargs;
                    llvm::Value* argsArr;
                    if (nParams > 0) {
                        argsArr = builder.CreateAlloca(tipoLatValor, builder.getInt64(nParams),
                                                        "estatico_args");
                        for (size_t i = 0; i < nParams; i++) {
                            llvm::Value* v;
                            if (i < nargs) {
                                v = genExpr(*n->argumentos[i], builder, modulo, variables);
                            } else if (metodoEstatico->parametros[i].valorDefecto) {
                                v = genExpr(*metodoEstatico->parametros[i].valorDefecto,
                                            builder, modulo, variables);
                            } else {
                                v = builder.CreateAlloca(tipoLatValor, nullptr, "estatico_arg_nulo");
                                llvm::Function* fnNulo = abi_->declarar(modulo, "lat_nulo");
                                if (!fnNulo) return nullptr;
                                builder.CreateCall(fnNulo, {v});
                            }
                            if (!v) return nullptr;
                            llvm::Value* slot =
                                builder.CreateGEP(tipoLatValor, argsArr, builder.getInt64(i), "estatico_arg");
                            builder.CreateStore(builder.CreateLoad(tipoLatValor, v), slot);
                        }
                    } else {
                        argsArr = llvm::ConstantPointerNull::get(llvm::PointerType::get(*contexto_, 0));
                    }
                    llvm::Value* celdaRet = builder.CreateAlloca(tipoLatValor, nullptr, "estatico_ret");
                    builder.CreateCall(fnMetodo, {celdaRet, builder.getInt32((int)nParams), argsArr});
                    return celdaRet;
                }
            }

            // Llamada a método de objeto / módulo dinámico:
            // lat_obj_llamar_metodo(objeto, nombre, nargs, args...) -- mismo
            // fallback dinámico que GeneradorC::genLlamada usa tanto para
            // "milib.funcionExportada(args)" (objeto de tipo LAT_MODULO,
            // Reto 7 del plan) como para "instancia.metodo(args)" (objeto de
            // tipo LAT_OBJETO, una vez la Fase L8 sepa construir instancias
            // -- este fallback no necesita seguimiento de clases/estructuras
            // porque el despacho ya es dinámico en runtime vía el
            // diccionario de métodos del objeto). Métodos ESTÁTICOS
            // (NombreClase.metodo(...), que no pasan por 'este' y sí
            // requieren resolver en tiempo de compilación si 'NombreClase'
            // es una clase/estructura conocida) siguen pendientes de la Fase
            // L8: GeneradorLLVM todavía no lleva una tabla clases_/
            // estructuras_ análoga a la de GeneradorC.
            llvm::Value* objeto = genExpr(*am->objeto, builder, modulo, variables);
            if (!objeto) return nullptr;
            llvm::Function* fn = abi_->declarar(modulo, "lat_obj_llamar_metodo_llvm_args");
            if (!fn) return nullptr;
            llvm::Value* nombreC =
                builder.CreateGlobalStringPtr(am->miembro, "metodo_nombre", 0, &modulo);
            llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "metodo_ret");
            std::vector<llvm::Value*> valores;
            for (auto& a : n->argumentos) {
                llvm::Value* v = genExpr(*a, builder, modulo, variables);
                if (!v) return nullptr;
                valores.push_back(v);
            }
            llvm::Value* arreglo = empaquetarLatValores(valores, builder, tipoLatValor);
            builder.CreateCall(fn, {celda, objeto, nombreC,
                                    builder.getInt32((int)valores.size()), arreglo});
            return celda;
        }

        return llamarFuncionDinamica();
    }
    if (auto* n = dynamic_cast<DiccionarioLiteral*>(&expr)) {
        llvm::Function* fn = abi_->declarar(modulo, "lat_dic_de_args");
        llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "dic_lit");
        std::vector<llvm::Value*> valores;
        for (auto& par : n->pares) {
            llvm::Value* clave = genExpr(*par.clave, builder, modulo, variables);
            llvm::Value* valor = genExpr(*par.valor, builder, modulo, variables);
            if (!clave || !valor) return nullptr;
            valores.push_back(clave);
            valores.push_back(valor);
        }
        llvm::Value* arreglo = empaquetarLatValores(valores, builder, tipoLatValor);
        builder.CreateCall(fn, {celda, builder.getInt64(n->pares.size()), arreglo});
        return celda;
    }
    if (auto* n = dynamic_cast<NuevoExpr*>(&expr)) {
        if (n->esArreglo) {
            llvm::Function* fnArr = abi_->declarar(modulo, "lat_arreglo_nuevo");
            llvm::Function* fnMulti = abi_->declarar(modulo, "lat_arreglo_nuevo_multi");
            llvm::Function* fnAnum = abi_->declarar(modulo, "lat_anumero");
            if (!fnArr || !fnAnum) return nullptr;
            auto* i64Ty = llvm::Type::getInt64Ty(*contexto_);
            auto tamAI64 = [&](Expresion* e) -> llvm::Value* {
                llvm::Value* tamVal = genExpr(*e, builder, modulo, variables);
                if (!tamVal) return llvm::ConstantInt::get(i64Ty, 0);
                llvm::Value* tmpNum = builder.CreateAlloca(tipoLatValor, nullptr, "arreglo_tam");
                builder.CreateCall(fnAnum, {tmpNum, tamVal});
                llvm::Value* campoNum = builder.CreateStructGEP(tipoLatValor, tmpNum, 1, "arreglo_tam_union");
                llvm::Value* dbl = builder.CreateLoad(llvm::Type::getDoubleTy(*contexto_), campoNum, "arreglo_tam_dbl");
                return builder.CreateFPToUI(dbl, i64Ty, "arreglo_tam_i64");
            };
            llvm::Value* tipoEl = builder.getInt32(tipoAnotadoALatTipo(n->tipoElemento));
            llvm::Value* claseC = builder.CreateGlobalStringPtr(
                n->tipoElemento == TipoAnotado::Objeto ? n->tipoElementoClase : "", "arreglo_clase", 0, &modulo);
            llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "arreglo_nuevo");
            if (n->tamanosArreglo.size() > 1 && fnMulti) {
                auto* arrTy = llvm::ArrayType::get(i64Ty, n->tamanosArreglo.size());
                llvm::Value* dimsAlloca = builder.CreateAlloca(arrTy, nullptr, "dims_arr");
                for (size_t i = 0; i < n->tamanosArreglo.size(); i++) {
                    llvm::Value* slot = builder.CreateInBoundsGEP(arrTy, dimsAlloca,
                        {llvm::ConstantInt::get(i64Ty, 0), llvm::ConstantInt::get(i64Ty, i)});
                    builder.CreateStore(tamAI64(n->tamanosArreglo[i].get()), slot);
                }
                llvm::Value* dimsPtr = builder.CreateInBoundsGEP(arrTy, dimsAlloca,
                    {llvm::ConstantInt::get(i64Ty, 0), llvm::ConstantInt::get(i64Ty, 0)});
                builder.CreateCall(fnMulti, {celda, llvm::ConstantInt::get(i64Ty, n->tamanosArreglo.size()), dimsPtr, tipoEl, claseC});
                return celda;
            }
            Expresion* tamExpr = !n->tamanosArreglo.empty() ? n->tamanosArreglo[0].get() : n->tamanoArreglo.get();
            llvm::Value* tamI64 = tamAI64(tamExpr);
            builder.CreateCall(fnArr, {celda, tamI64, tipoEl, claseC});
            return celda;
        }
        // (Fase L8) Mismo mapeo 1:1 que GeneradorC::genExpr(NuevoExpr) -- ver
        // el comentario de esta fase en compiler_llvm.h para el resumen del
        // algoritmo (ancestría + registro de campos/métodos + constructor).
        llvm::Function* fnObjNuevo = abi_->declarar(modulo, "lat_obj_nuevo");
        llvm::Function* fnObjSetClase = abi_->declarar(modulo, "lat_obj_set_clase");
        llvm::Function* fnObjSet = abi_->declarar(modulo, "lat_obj_set");
        llvm::Function* fnObjSetMetodo = abi_->declarar(modulo, "lat_obj_set_metodo");
        llvm::Function* fnFuncionNueva = abi_->declarar(modulo, "lat_funcion_nueva_llvm");

        llvm::Value* obj = builder.CreateAlloca(tipoLatValor, nullptr, "obj_nuevo");

        auto itC = clases_.find(n->clase);
        if (itC != clases_.end()) {
            ClaseDef* c = itC->second;

            // Cadena de ascendencia (de la hoja a la raíz) -- lat_obj_nuevo
            // crea el objeto con el nombre del ancestro más antiguo, y cada
            // lat_obj_set_clase posterior (de la raíz hacia la hoja) va
            // registrando el resto de la cadena, para que
            // lat_obj_es_instancia reconozca a los ancestros tras la
            // herencia -- mismo algoritmo que GeneradorC.
            std::vector<ClaseDef*> cadena;
            for (ClaseDef* t = c; t;) {
                cadena.push_back(t);
                if (t->padre.empty()) break;
                auto itPadreTipo = clases_.find(t->padre);
                t = (itPadreTipo != clases_.end()) ? itPadreTipo->second : nullptr;
            }
            llvm::Value* nombreRaiz =
                builder.CreateGlobalStringPtr(cadena.back()->nombre, "obj_clase_raiz", 0, &modulo);
            builder.CreateCall(fnObjNuevo, {obj, nombreRaiz});
            for (size_t i = cadena.size() - 1; i-- > 0;) {
                llvm::Value* nombreNivel =
                    builder.CreateGlobalStringPtr(cadena[i]->nombre, "obj_clase_nivel", 0, &modulo);
                builder.CreateCall(fnObjSetClase, {obj, nombreNivel});
            }

            std::function<void(ClaseDef*)> registrarTipo = [&](ClaseDef* tipo) {
                if (!tipo) return;
                if (!tipo->padre.empty()) {
                    auto itPadre = clases_.find(tipo->padre);
                    if (itPadre != clases_.end()) registrarTipo(itPadre->second);
                }
                for (CampoDef& campo : tipo->campos) {
                    if (!campo.valorDefecto) continue;
                    llvm::Value* valor = genExpr(*campo.valorDefecto, builder, modulo, variables);
                    if (!valor) continue;
                    llvm::Value* nombreCampo =
                        builder.CreateGlobalStringPtr(campo.nombre, "obj_campo_nombre", 0, &modulo);
                    builder.CreateCall(fnObjSet, {obj, nombreCampo, valor});
                }
                for (MetodoDef& metodo : tipo->metodos) {
                    if (metodo.esConstructor || metodo.esEstatico || metodo.esAbstracto) continue;
                    llvm::Function* metodoFn = declararMetodo(tipo->nombre, metodo, modulo);
                    llvm::Value* nombreMetodo =
                        builder.CreateGlobalStringPtr(metodo.nombre, "obj_metodo_nombre", 0, &modulo);
                    llvm::Value* celdaFn = builder.CreateAlloca(tipoLatValor, nullptr, "obj_metodo_valor");
                    builder.CreateCall(fnFuncionNueva, {celdaFn, metodoFn});
                    builder.CreateCall(fnObjSetMetodo, {obj, nombreMetodo, celdaFn});
                }
            };
            registrarTipo(c);

            MetodoDef* ctor = nullptr;
            for (MetodoDef& metodo : c->metodos) {
                if (metodo.esConstructor) {
                    ctor = &metodo;
                    break;
                }
            }
            if (ctor) {
                llvm::Function* fnCtor = declararMetodo(c->nombre, *ctor, modulo);
                size_t nParams = ctor->parametros.size();
                if (nParams < n->argumentos.size()) nParams = n->argumentos.size();
                size_t nargsTotal = nParams + 1;
                llvm::Value* argsArr =
                    builder.CreateAlloca(tipoLatValor, builder.getInt64(nargsTotal), "ctor_args");
                llvm::Value* slot0 = builder.CreateGEP(tipoLatValor, argsArr, builder.getInt64(0), "ctor_arg0");
                builder.CreateStore(builder.CreateLoad(tipoLatValor, obj), slot0);
                for (size_t i = 0; i < nParams; i++) {
                    llvm::Value* v;
                    if (i < n->argumentos.size()) {
                        v = genExpr(*n->argumentos[i], builder, modulo, variables);
                    } else if (ctor->parametros[i].valorDefecto) {
                        v = genExpr(*ctor->parametros[i].valorDefecto, builder, modulo, variables);
                    } else {
                        v = builder.CreateAlloca(tipoLatValor, nullptr, "ctor_arg_nulo");
                        llvm::Function* fnNulo = abi_->declarar(modulo, "lat_nulo");
                        if (!fnNulo) return nullptr;
                        builder.CreateCall(fnNulo, {v});
                    }
                    if (!v) return nullptr;
                    llvm::Value* slot =
                        builder.CreateGEP(tipoLatValor, argsArr, builder.getInt64(i + 1), "ctor_arg");
                    builder.CreateStore(builder.CreateLoad(tipoLatValor, v), slot);
                }
                llvm::Value* ctorRet = builder.CreateAlloca(tipoLatValor, nullptr, "ctor_ret");
                builder.CreateCall(fnCtor, {ctorRet, builder.getInt32((int)nargsTotal), argsArr});
            }
        } else {
            llvm::Value* nombreLiteral =
                builder.CreateGlobalStringPtr(n->clase, "obj_clase_nombre_lit", 0, &modulo);
            builder.CreateCall(fnObjNuevo, {obj, nombreLiteral});

            auto itE = estructuras_.find(n->clase);
            if (itE != estructuras_.end()) {
                EstructuraDef* e = itE->second;
                for (CampoDef& campo : e->campos) {
                    if (!campo.valorDefecto) continue;
                    llvm::Value* valor = genExpr(*campo.valorDefecto, builder, modulo, variables);
                    if (!valor) continue;
                    llvm::Value* nombreCampo =
                        builder.CreateGlobalStringPtr(campo.nombre, "obj_campo_nombre", 0, &modulo);
                    builder.CreateCall(fnObjSet, {obj, nombreCampo, valor});
                }
                for (MetodoDef& metodo : e->metodos) {
                    if (metodo.esConstructor || metodo.esEstatico || metodo.esAbstracto) continue;
                    llvm::Function* metodoFn = declararMetodo(e->nombre, metodo, modulo);
                    llvm::Value* nombreMetodo =
                        builder.CreateGlobalStringPtr(metodo.nombre, "obj_metodo_nombre", 0, &modulo);
                    llvm::Value* celdaFn = builder.CreateAlloca(tipoLatValor, nullptr, "obj_metodo_valor");
                    builder.CreateCall(fnFuncionNueva, {celdaFn, metodoFn});
                    builder.CreateCall(fnObjSetMetodo, {obj, nombreMetodo, celdaFn});
                }

                MetodoDef* ctor = nullptr;
                for (MetodoDef& metodo : e->metodos) {
                    if (metodo.esConstructor) {
                        ctor = &metodo;
                        break;
                    }
                }
                if (ctor) {
                    llvm::Function* fnCtor = declararMetodo(e->nombre, *ctor, modulo);
                    size_t nParams = ctor->parametros.size();
                    if (nParams < n->argumentos.size()) nParams = n->argumentos.size();
                    size_t nargsTotal = nParams + 1;
                    llvm::Value* argsArr =
                        builder.CreateAlloca(tipoLatValor, builder.getInt64(nargsTotal), "ctor_args");
                    llvm::Value* slot0 =
                        builder.CreateGEP(tipoLatValor, argsArr, builder.getInt64(0), "ctor_arg0");
                    builder.CreateStore(builder.CreateLoad(tipoLatValor, obj), slot0);
                    for (size_t i = 0; i < nParams; i++) {
                        llvm::Value* v;
                        if (i < n->argumentos.size()) {
                            v = genExpr(*n->argumentos[i], builder, modulo, variables);
                        } else if (ctor->parametros[i].valorDefecto) {
                            v = genExpr(*ctor->parametros[i].valorDefecto, builder, modulo, variables);
                        } else {
                            v = builder.CreateAlloca(tipoLatValor, nullptr, "ctor_arg_nulo");
                            llvm::Function* fnNulo = abi_->declarar(modulo, "lat_nulo");
                            if (!fnNulo) return nullptr;
                            builder.CreateCall(fnNulo, {v});
                        }
                        if (!v) return nullptr;
                        llvm::Value* slot =
                            builder.CreateGEP(tipoLatValor, argsArr, builder.getInt64(i + 1), "ctor_arg");
                        builder.CreateStore(builder.CreateLoad(tipoLatValor, v), slot);
                    }
                    llvm::Value* ctorRet = builder.CreateAlloca(tipoLatValor, nullptr, "ctor_ret");
                    builder.CreateCall(fnCtor, {ctorRet, builder.getInt32((int)nargsTotal), argsArr});
                }
            }
        }
        return obj;
    }
    if (auto* n = dynamic_cast<EsExpr*>(&expr)) {
        // "expr es Clase" -- comprobación en tiempo de ejecución por nombre,
        // no necesita ninguna tabla estática (paridad con
        // GeneradorC::genExpr(EsExpr)).
        llvm::Value* objeto = genExpr(*n->objeto, builder, modulo, variables);
        if (!objeto) return nullptr;
        llvm::Function* fnEsInstancia = abi_->declarar(modulo, "lat_obj_es_instancia");
        llvm::Value* claseC = builder.CreateGlobalStringPtr(n->clase, "es_clase_nombre", 0, &modulo);
        llvm::Value* esInstancia = builder.CreateCall(fnEsInstancia, {objeto, claseC}, "es_instancia");
        llvm::Function* fnLogico = abi_->declarar(modulo, "lat_logico");
        llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "es_resultado");
        builder.CreateCall(fnLogico, {celda, esInstancia});
        return celda;
    }
    if (dynamic_cast<AccesoEste*>(&expr)) {
        auto it = variables.find("este");
        return it == variables.end() ? nullptr : it->second;
    }

    // Todos los nodos de Expresion reales están cubiertos arriba (Fases
    // L3-L8); nullptr aquí solo puede significar un tipo de nodo que el
    // parser nunca produce.
    return nullptr;
}

std::unordered_map<std::string, llvm::Value*> GeneradorLLVM::declararLocales(
    const std::set<std::string>& nombres, llvm::IRBuilder<>& entryBuilder, llvm::Module& modulo) {
    llvm::StructType* tipoLatValor = abi_->tipoLatValor();
    llvm::Function* fnNulo = abi_->declarar(modulo, "lat_nulo");

    std::unordered_map<std::string, llvm::Value*> variables;
    for (const std::string& nombre : nombres) {
        llvm::Value* celda = entryBuilder.CreateAlloca(tipoLatValor, nullptr, "v_" + nombre);
        entryBuilder.CreateCall(fnNulo, {celda});
        variables[nombre] = celda;
    }
    return variables;
}

void GeneradorLLVM::genAsignacionDestino(
    Expresion& destino, llvm::Value* valorCelda, llvm::IRBuilder<>& builder, llvm::Module& modulo,
    const std::unordered_map<std::string, llvm::Value*>& variables) {
    llvm::StructType* tipoLatValor = abi_->tipoLatValor();

    if (auto* id = dynamic_cast<Identificador*>(&destino)) {
        auto it = variables.find(id->nombre);
        if (it == variables.end()) return;
        builder.CreateStore(builder.CreateLoad(tipoLatValor, valorCelda), it->second);
        return;
    }
    if (auto* ai = dynamic_cast<AccesoIndice*>(&destino)) {
        llvm::Value* objeto = genExpr(*ai->objeto, builder, modulo, variables);
        llvm::Value* indice = genExpr(*ai->indice, builder, modulo, variables);
        if (!objeto || !indice) return;
        llvm::Function* fn = abi_->declarar(modulo, "lat_asignar_indice");
        builder.CreateCall(fn, {objeto, indice, valorCelda});
        return;
    }
    if (auto* am = dynamic_cast<AccesoMiembro*>(&destino)) {
        llvm::Value* objeto = genExpr(*am->objeto, builder, modulo, variables);
        if (!objeto) return;
        llvm::Function* fnCadena = abi_->declarar(modulo, "lat_cadena");
        llvm::Value* clave = builder.CreateAlloca(tipoLatValor, nullptr, "miembro_clave");
        llvm::Value* datos =
            builder.CreateGlobalStringPtr(am->miembro, "miembro_nombre", /*AddressSpace=*/0, &modulo);
        builder.CreateCall(fnCadena, {clave, datos});
        llvm::Function* fn = abi_->declarar(modulo, "lat_asignar_indice");
        builder.CreateCall(fn, {objeto, clave, valorCelda});
        return;
    }
    // Otro tipo de destino: no debería llegar aquí (el analizador semántico
    // ya rechaza lvalues inválidos antes de llegar al backend).
}

llvm::Value* GeneradorLLVM::genEsVerdadero(llvm::Value* celda, llvm::IRBuilder<>& builder,
                                            llvm::Module& modulo) {
    if (!celda) return builder.getInt1(false);
    llvm::Function* fn = abi_->declarar(modulo, "lat_es_verdadero");
    llvm::Value* i32 = builder.CreateCall(fn, {celda}, "es_verdadero");
    return builder.CreateICmpNE(i32, builder.getInt32(0), "cond");
}

void GeneradorLLVM::genAsignacion(
    Asignacion& asign, llvm::IRBuilder<>& builder, llvm::Module& modulo,
    const std::unordered_map<std::string, llvm::Value*>& variables) {
    llvm::StructType* tipoLatValor = abi_->tipoLatValor();

    auto conVerificacionDeTipo = [&](llvm::Value* valorCelda, TipoAnotado tipo,
                                     const std::string& nombreVar, int linea) -> llvm::Value* {
        if (tipo == TipoAnotado::Ninguno) return valorCelda;
        llvm::Function* fn = abi_->declarar(modulo, "lat_verificar_tipo");
        llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "verificado");
        llvm::Value* nombreC = builder.CreateGlobalStringPtr(nombreVar, "nombre_var", 0, &modulo);
        builder.CreateCall(fn, {celda, valorCelda, builder.getInt32(tipoAnotadoALatTipo(tipo)),
                                nombreC, builder.getInt32(linea)});
        return celda;
    };

    if (asign.destinos.size() == 1 && asign.valores.size() == 1) {
        TipoAnotado tipo = asign.tiposDestino.empty() ? TipoAnotado::Ninguno : asign.tiposDestino[0];
        llvm::Value* val = nullptr;
        // Azúcar: numero[] a = {1,2,3} -> lat_arreglo_de_args(...)
        if (tipo == TipoAnotado::Arreglo) {
            if (auto* lit = dynamic_cast<ListaLiteral*>(asign.valores[0].get())) {
                TipoAnotado tipoEl = asign.tiposElementoDestino.empty() ? TipoAnotado::Ninguno : asign.tiposElementoDestino[0];
                std::string claseEl = (tipoEl == TipoAnotado::Objeto && !asign.tiposElementoClaseDestino.empty())
                                          ? asign.tiposElementoClaseDestino[0] : "";
                llvm::Function* fnArrDe = abi_->declarar(modulo, "lat_arreglo_de_args");
                if (fnArrDe) {
                    std::vector<llvm::Value*> vals;
                    for (auto& el : lit->elementos) {
                        llvm::Value* v = genExpr(*el, builder, modulo, variables);
                        if (!v) return;
                        vals.push_back(v);
                    }
                    llvm::Value* arreglo = empaquetarLatValores(vals, builder, tipoLatValor);
                    llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "arreglo_lit");
                    llvm::Value* claseC = builder.CreateGlobalStringPtr(claseEl, "arreglo_clase", 0, &modulo);
                    builder.CreateCall(fnArrDe, {celda, builder.getInt64(vals.size()),
                                                 builder.getInt32(tipoAnotadoALatTipo(tipoEl)),
                                                 claseC, arreglo});
                    val = celda;
                }
            }
        }
        if (!val) val = genExpr(*asign.valores[0], builder, modulo, variables);
        if (!val) return;
        std::string nombreVar;
        if (auto* id = dynamic_cast<Identificador*>(asign.destinos[0].get())) nombreVar = id->nombre;
        val = conVerificacionDeTipo(val, tipo, nombreVar, asign.linea);
        genAsignacionDestino(*asign.destinos[0], val, builder, modulo, variables);
        return;
    }

    // Asignación múltiple con una sola llamada que retorna varios valores
    // (estilo Go): "a, b = f()" desempaqueta la lista retornada.
    if (asign.destinos.size() > 1 && asign.valores.size() == 1 &&
        dynamic_cast<Llamada*>(asign.valores[0].get())) {
        llvm::Value* rCelda = genExpr(*asign.valores[0], builder, modulo, variables);
        if (!rCelda) return;
        for (size_t i = 0; i < asign.destinos.size(); i++) {
            llvm::Value* elemCelda =
                builder.CreateAlloca(tipoLatValor, nullptr, "desempaquetado_elem");
            llvm::Function* fn = abi_->declarar(modulo, "lat_desempaquetar_elem");
            builder.CreateCall(fn, {elemCelda, rCelda,
                                    builder.getInt64(static_cast<int>(i))});
            genAsignacionDestino(*asign.destinos[i], elemCelda, builder, modulo,
                                 variables);
        }
        return;
    }

    // Asignación múltiple: se evalúan TODOS los valores a celdas temporales
    // antes de asignar ningún destino -- igual que GeneradorC (que usa
    // temporales _tN) y no en el orden entrelazado que produciría reusar
    // directamente las celdas de las variables si origen y destino se
    // solapan (p.ej. "a, b = b, a").
    llvm::Function* fnNulo = abi_->declarar(modulo, "lat_nulo");
    std::vector<llvm::Value*> temporales;
    for (auto& v : asign.valores) {
        llvm::Value* val = genExpr(*v, builder, modulo, variables);
        llvm::Value* temp = builder.CreateAlloca(tipoLatValor, nullptr, "asig_tmp");
        if (val)
            builder.CreateStore(builder.CreateLoad(tipoLatValor, val), temp);
        else
            builder.CreateCall(fnNulo, {temp});
        temporales.push_back(temp);
    }
    for (size_t i = 0; i < asign.destinos.size(); i++) {
        llvm::Value* rhs;
        if (i < temporales.size()) {
            rhs = temporales[i];
        } else {
            rhs = builder.CreateAlloca(tipoLatValor, nullptr, "asig_tmp_nulo");
            builder.CreateCall(fnNulo, {rhs});
        }
        genAsignacionDestino(*asign.destinos[i], rhs, builder, modulo, variables);
    }
}

namespace {
// Un basic block ya terminado (CreateCondBr/CreateBr/CreateRet ya emitido --
// p.ej. por un `romper` dentro del cuerpo que se acaba de traducir) no puede
// recibir más instrucciones: hacerlo produce IR inválido, no solo código
// muerto (a diferencia de C, donde una sentencia tras `break;` simplemente
// nunca se ejecuta pero sigue siendo sintaxis válida). genBloque/genSentencia
// consultan esto antes de cerrar cada construcción con un salto al bloque de
// continuación.
bool bloqueTerminado(llvm::IRBuilder<>& builder) {
    return builder.GetInsertBlock()->getTerminator() != nullptr;
}
}  // namespace

// PLAN_PERF: celda compartida por todas las llamadas a lat_recoger de una
// función. Se crea en el entry block para que un bucle no apile allocas.
llvm::Value* GeneradorLLVM::celdaRecogerNulo(llvm::Function* fn, llvm::Module& modulo) {
    // Sin caché entre funciones: los módulos de prueba se destruyen y una
    // Function nueva puede reutilizar la dirección de una anterior. Crear la
    // celda siempre en el entry block (nunca dentro de un bucle) es seguro y
    // barato: el compilador C hace exactamente lo mismo con un temporal.
    llvm::BasicBlock& entrada = fn->getEntryBlock();
    llvm::IRBuilder<> entryBuilder(&entrada, entrada.begin());
    llvm::Value* celda = entryBuilder.CreateAlloca(abi_->tipoLatValor(), nullptr, "recoger_nulo");
    llvm::Function* fnNulo = abi_->declarar(modulo, "lat_nulo");
    entryBuilder.CreateCall(fnNulo, {celda});
    return celda;
}

void GeneradorLLVM::emitirMarcoRaices(llvm::IRBuilder<>& builder, llvm::Module& modulo,
                                      const std::vector<llvm::Value*>& celdas) {
    llvm::PointerType* tipoPuntero = llvm::PointerType::get(*contexto_, 0);
    size_t n = celdas.size();
    llvm::Value* arreglo =
        builder.CreateAlloca(tipoPuntero, builder.getInt64(n ? n : 1), "_raices");
    for (size_t i = 0; i < n; ++i) {
        llvm::Value* slot = builder.CreateGEP(tipoPuntero, arreglo, builder.getInt64(i), "raiz");
        builder.CreateStore(celdas[i], slot);
    }
    if (n == 0) {
        llvm::Value* slot = builder.CreateGEP(tipoPuntero, arreglo, builder.getInt64(0), "raiz");
        builder.CreateStore(llvm::ConstantPointerNull::get(tipoPuntero), slot);
    }
    llvm::Function* fn = abi_->declarar(modulo, "lat_raices_empujar");
    builder.CreateCall(fn, {arreglo, builder.getInt64(n)});
}

void GeneradorLLVM::emitirLiberarBloqueos(llvm::IRBuilder<>& builder, llvm::Module& modulo,
                                          size_t desde) {
    llvm::Function* fn = abi_->declarar(modulo, "lat_hilo_salir");
    for (size_t i = bloqueosActivos_.size(); i > desde; --i)
        builder.CreateCall(fn, {bloqueosActivos_[i - 1]});
}

void GeneradorLLVM::entrarBucle(llvm::BasicBlock* salida, llvm::BasicBlock* continuacion) {
    pilaSalidasBucle_.push_back(salida);
    pilaContinuacionesBucle_.push_back(continuacion);
    bloqueosPorBucle_.push_back(bloqueosActivos_.size());
}

void GeneradorLLVM::salirBucle() {
    pilaSalidasBucle_.pop_back();
    pilaContinuacionesBucle_.pop_back();
    bloqueosPorBucle_.pop_back();
}

void GeneradorLLVM::emitirSacarRaices(llvm::IRBuilder<>& builder, llvm::Module& modulo) {
    llvm::Function* fn = abi_->declarar(modulo, "lat_raices_sacar");
    builder.CreateCall(fn, {});
}

void GeneradorLLVM::emitirRecoger(llvm::IRBuilder<>& builder, llvm::Module& modulo,
                                  llvm::Value* celda) {
    llvm::Function* fn = abi_->declarar(modulo, "lat_recoger");
    builder.CreateCall(fn, {celda});
}

void GeneradorLLVM::emitirRecogerNulo(llvm::IRBuilder<>& builder, llvm::Module& modulo) {
    emitirRecoger(builder, modulo, celdaRecogerNulo(builder.GetInsertBlock()->getParent(), modulo));
}

void GeneradorLLVM::emitirTemporal(llvm::IRBuilder<>& builder, llvm::Module& modulo,
                                   llvm::Value* celda) {
    llvm::Function* fn = abi_->declarar(modulo, "lat_raices_empujar_temporal");
    builder.CreateCall(fn, {celda});
}

void GeneradorLLVM::emitirSacarTemporal(llvm::IRBuilder<>& builder, llvm::Module& modulo) {
    llvm::Function* fn = abi_->declarar(modulo, "lat_raices_sacar_temporal");
    builder.CreateCall(fn, {});
}


llvm::BasicBlock* GeneradorLLVM::bloqueEtiqueta(const std::string& nombre) {
    auto it = etiquetasBloques_.find(nombre);
    if (it != etiquetasBloques_.end()) return it->second;
    if (!funcionEtiquetas_) return nullptr;
    llvm::BasicBlock* bb = llvm::BasicBlock::Create(*contexto_, "lbl_" + nombre, funcionEtiquetas_);
    etiquetasBloques_[nombre] = bb;
    return bb;
}
void GeneradorLLVM::genBloque(const ListaSent& cuerpo, llvm::IRBuilder<>& builder, llvm::Module& modulo,
                              const std::unordered_map<std::string, llvm::Value*>& variables) {
    for (const auto& s : cuerpo) {
        if (!s) continue;
        if (bloqueTerminado(builder)) {
            // Tras un salto (romper/retornar/ir_a) el bloque actual ya terminó.
            // Aun así debemos materializar etiquetas para que un ir_a hacia
            // adelante pueda enlazarse y el código tras la etiqueta se genere.
            if (dynamic_cast<Etiqueta*>(s.get())) {
                genSentencia(*s, builder, modulo, variables);
            }
            continue;
        }
        genSentencia(*s, builder, modulo, variables);
        if (!bloqueTerminado(builder)) emitirRecogerNulo(builder, modulo);
    }
}

void GeneradorLLVM::genSentencia(Sentencia& s, llvm::IRBuilder<>& builder, llvm::Module& modulo,
                                 const std::unordered_map<std::string, llvm::Value*>& variables) {
    llvm::StructType* tipoLatValor = abi_->tipoLatValor();

    if (auto* a = dynamic_cast<Asignacion*>(&s)) {
        genAsignacion(*a, builder, modulo, variables);
        return;
    }
    if (auto* es = dynamic_cast<ExprSentencia*>(&s)) {
        llvm::Value* valor = genExpr(*es->expr, builder, modulo, variables);
        // PLAN_REPL.md (D7, R3): eco estilo Julia. Solo la ultima
        // ExprSentencia de la celda activa este flag; el valor se conserva en
        // __repl_resultado (que el host lee tras la ejecucion) y en `ans`.
        if (capturarResultado_ && valor) {
            llvm::Value* contenido = builder.CreateLoad(tipoLatValor, valor);
            if (globalResultado_) builder.CreateStore(contenido, globalResultado_);
            if (globalAns_) builder.CreateStore(contenido, globalAns_);
        }
        return;
    }
    if (auto* si = dynamic_cast<Si*>(&s)) {
        llvm::Function* fnActual = builder.GetInsertBlock()->getParent();
        llvm::BasicBlock* bloqueMerge = llvm::BasicBlock::Create(*contexto_, "si_fin", fnActual);

        llvm::Value* condCelda = genExpr(*si->condicion, builder, modulo, variables);
        llvm::Value* cond = genEsVerdadero(condCelda, builder, modulo);
        llvm::BasicBlock* bloqueEntonces =
            llvm::BasicBlock::Create(*contexto_, "si_entonces", fnActual);
        llvm::BasicBlock* bloqueSiguiente =
            llvm::BasicBlock::Create(*contexto_, "si_siguiente", fnActual);
        builder.CreateCondBr(cond, bloqueEntonces, bloqueSiguiente);

        builder.SetInsertPoint(bloqueEntonces);
        genBloque(si->entonces, builder, modulo, variables);
        if (!bloqueTerminado(builder)) builder.CreateBr(bloqueMerge);

        // Cadena de "osi": cada uno reutiliza el bloque "siguiente" del
        // anterior como su propio punto de entrada, igual que la cadena de
        // "} else if (...) {" que emite GeneradorC.
        for (auto& rama : si->osis) {
            builder.SetInsertPoint(bloqueSiguiente);
            llvm::Value* condOsiCelda = genExpr(*rama.condicion, builder, modulo, variables);
            llvm::Value* condOsi = genEsVerdadero(condOsiCelda, builder, modulo);
            llvm::BasicBlock* bloqueCuerpoOsi =
                llvm::BasicBlock::Create(*contexto_, "si_osi", fnActual);
            llvm::BasicBlock* bloqueSiguienteOsi =
                llvm::BasicBlock::Create(*contexto_, "si_siguiente", fnActual);
            builder.CreateCondBr(condOsi, bloqueCuerpoOsi, bloqueSiguienteOsi);

            builder.SetInsertPoint(bloqueCuerpoOsi);
            genBloque(rama.cuerpo, builder, modulo, variables);
            if (!bloqueTerminado(builder)) builder.CreateBr(bloqueMerge);

            bloqueSiguiente = bloqueSiguienteOsi;
        }

        builder.SetInsertPoint(bloqueSiguiente);
        if (si->tieneSino) genBloque(si->sino, builder, modulo, variables);
        if (!bloqueTerminado(builder)) builder.CreateBr(bloqueMerge);

        builder.SetInsertPoint(bloqueMerge);
        return;
    }
    if (auto* el = dynamic_cast<Elegir*>(&s)) {
        // Cadena de comparaciones (lat_igual + lat_es_verdadero), nunca un
        // SwitchInst nativo de LLVM -- ver Reto 8 del plan: los valores de
        // caso son expresiones dinámicas evaluadas en runtime, no enteros
        // constantes de compilación.
        llvm::Value* opcion = genExpr(*el->opcion, builder, modulo, variables);
        if (!opcion) return;
        emitirTemporal(builder, modulo, opcion);  // vive hasta el fin de elegir

        llvm::Function* fnActual = builder.GetInsertBlock()->getParent();
        llvm::BasicBlock* bloqueMerge = llvm::BasicBlock::Create(*contexto_, "elegir_fin", fnActual);
        llvm::Function* fnIgual = abi_->declarar(modulo, "lat_igual");

        llvm::BasicBlock* bloqueSiguiente = builder.GetInsertBlock();
        for (auto& caso : el->casos) {
            // Un caso puede tener varios valores (caso 'B', 'C:'); todos
            // comparten el mismo cuerpo: cada uno compara y, si coincide,
            // salta al cuerpo del caso.
            llvm::BasicBlock* bloqueCuerpo =
                llvm::BasicBlock::Create(*contexto_, "elegir_caso", fnActual);
            for (auto& valor : caso.valores) {
                builder.SetInsertPoint(bloqueSiguiente);
                llvm::Value* valorCaso = genExpr(*valor, builder, modulo, variables);
                llvm::Value* cond;
                if (valorCaso) {
                    llvm::Value* igualdad =
                        builder.CreateAlloca(tipoLatValor, nullptr, "elegir_igual");
                    builder.CreateCall(fnIgual, {igualdad, opcion, valorCaso});
                    cond = genEsVerdadero(igualdad, builder, modulo);
                } else {
                    cond = builder.getInt1(false);
                }
                llvm::BasicBlock* bloqueSiguienteValor =
                    llvm::BasicBlock::Create(*contexto_, "elegir_siguiente", fnActual);
                builder.CreateCondBr(cond, bloqueCuerpo, bloqueSiguienteValor);
                bloqueSiguiente = bloqueSiguienteValor;
            }

            builder.SetInsertPoint(bloqueCuerpo);
            genBloque(caso.cuerpo, builder, modulo, variables);
            if (!bloqueTerminado(builder)) builder.CreateBr(bloqueMerge);
        }

        builder.SetInsertPoint(bloqueSiguiente);
        if (el->tieneDefecto) genBloque(el->defecto, builder, modulo, variables);
        if (!bloqueTerminado(builder)) builder.CreateBr(bloqueMerge);

        builder.SetInsertPoint(bloqueMerge);
        emitirSacarTemporal(builder, modulo);
        return;
    }
    if (auto* mi = dynamic_cast<Mientras*>(&s)) {
        llvm::Function* fnActual = builder.GetInsertBlock()->getParent();
        llvm::BasicBlock* bloqueHeader =
            llvm::BasicBlock::Create(*contexto_, "mientras_header", fnActual);
        llvm::BasicBlock* bloqueCuerpo =
            llvm::BasicBlock::Create(*contexto_, "mientras_cuerpo", fnActual);
        llvm::BasicBlock* bloqueSalida =
            llvm::BasicBlock::Create(*contexto_, "mientras_fin", fnActual);

        builder.CreateBr(bloqueHeader);
        builder.SetInsertPoint(bloqueHeader);
        llvm::Value* condCelda = genExpr(*mi->condicion, builder, modulo, variables);
        llvm::Value* cond = genEsVerdadero(condCelda, builder, modulo);
        builder.CreateCondBr(cond, bloqueCuerpo, bloqueSalida);

        builder.SetInsertPoint(bloqueCuerpo);
        entrarBucle(bloqueSalida, bloqueHeader);
        genBloque(mi->cuerpo, builder, modulo, variables);
        salirBucle();
        if (!bloqueTerminado(builder)) builder.CreateBr(bloqueHeader);

        builder.SetInsertPoint(bloqueSalida);
        return;
    }
    if (auto* de = dynamic_cast<Desde*>(&s)) {
        if (de->inicio) genSentencia(*de->inicio, builder, modulo, variables);

        llvm::Function* fnActual = builder.GetInsertBlock()->getParent();
        llvm::BasicBlock* bloqueHeader =
            llvm::BasicBlock::Create(*contexto_, "desde_header", fnActual);
        llvm::BasicBlock* bloqueCuerpo =
            llvm::BasicBlock::Create(*contexto_, "desde_cuerpo", fnActual);
        llvm::BasicBlock* bloqueLatch =
            llvm::BasicBlock::Create(*contexto_, "desde_incremento", fnActual);
        llvm::BasicBlock* bloqueSalida =
            llvm::BasicBlock::Create(*contexto_, "desde_fin", fnActual);

        builder.CreateBr(bloqueHeader);
        builder.SetInsertPoint(bloqueHeader);
        llvm::Value* condCelda = genExpr(*de->condicion, builder, modulo, variables);
        llvm::Value* cond = genEsVerdadero(condCelda, builder, modulo);
        builder.CreateCondBr(cond, bloqueCuerpo, bloqueSalida);

        // El incremento vive en su propio bloque ("latch"), después del
        // cuerpo -- un `romper` salta a bloqueSalida y un `continuar` salta al
        // latch (ejecuta el incremento y luego la condición), igual que el C.
        builder.SetInsertPoint(bloqueCuerpo);
        entrarBucle(bloqueSalida, bloqueLatch);
        genBloque(de->cuerpo, builder, modulo, variables);
        salirBucle();
        if (!bloqueTerminado(builder)) builder.CreateBr(bloqueLatch);

        builder.SetInsertPoint(bloqueLatch);
        if (de->incremento) genSentencia(*de->incremento, builder, modulo, variables);
        if (!bloqueTerminado(builder)) builder.CreateBr(bloqueHeader);

        builder.SetInsertPoint(bloqueSalida);
        return;
    }
    if (auto* pa = dynamic_cast<Para*>(&s)) {
        llvm::Value* iterable = genExpr(*pa->iterable, builder, modulo, variables);
        auto itVariable = variables.find(pa->variable);
        if (!iterable || itVariable == variables.end()) return;

        llvm::Function* fnInicio = abi_->declarar(modulo, "lat_rango_inicio");
        llvm::Function* fnContiene = abi_->declarar(modulo, "lat_rango_contiene");
        llvm::Function* fnSiguiente = abi_->declarar(modulo, "lat_rango_siguiente");
        llvm::Function* fnLongitud = abi_->declarar(modulo, "lat_longitud");
        llvm::Function* fnObtenerIndice = abi_->declarar(modulo, "lat_obtener_indice");
        llvm::Function* fnNulo = abi_->declarar(modulo, "lat_nulo");
        llvm::Function* fnNum = abi_->declarar(modulo, "lat_numero");
        if (!fnInicio || !fnContiene || !fnSiguiente || !fnLongitud || !fnObtenerIndice || !fnNulo || !fnNum) return;

        llvm::Function* fnActualFn = builder.GetInsertBlock()->getParent();
        llvm::Value* actual = builder.CreateAlloca(tipoLatValor, nullptr, "para_actual");
        builder.CreateCall(fnNulo, {actual});
        emitirTemporal(builder, modulo, iterable);
        emitirTemporal(builder, modulo, actual);

        // Si es rango, usar protocolo de rango; si no, iterar por índice.
        llvm::Value* tipoIterable = builder.CreateLoad(llvm::Type::getInt32Ty(*contexto_),
                                                       builder.CreateStructGEP(tipoLatValor, iterable, 0));
        llvm::Value* esRango = builder.CreateICmpEQ(tipoIterable, builder.getInt32(LAT_RANGO));
        llvm::BasicBlock* bbRango = llvm::BasicBlock::Create(*contexto_, "para_rango", fnActualFn);
        llvm::BasicBlock* bbIdx = llvm::BasicBlock::Create(*contexto_, "para_idx", fnActualFn);
        llvm::BasicBlock* bbFin = llvm::BasicBlock::Create(*contexto_, "para_fin", fnActualFn);
        builder.CreateCondBr(esRango, bbRango, bbIdx);

        // --- Rango ---
        builder.SetInsertPoint(bbRango);
        {
            llvm::Value* siguiente = builder.CreateAlloca(tipoLatValor, nullptr, "para_inc");
            builder.CreateCall(fnNulo, {siguiente});
            builder.CreateCall(fnInicio, {actual, iterable});
            emitirTemporal(builder, modulo, siguiente);
            llvm::BasicBlock* h = llvm::BasicBlock::Create(*contexto_, "para_header", fnActualFn);
            llvm::BasicBlock* c = llvm::BasicBlock::Create(*contexto_, "para_cuerpo", fnActualFn);
            llvm::BasicBlock* l = llvm::BasicBlock::Create(*contexto_, "para_siguiente", fnActualFn);
            llvm::BasicBlock* rFin = llvm::BasicBlock::Create(*contexto_, "para_rfin", fnActualFn);
            builder.CreateBr(h);
            builder.SetInsertPoint(h);
            llvm::Value* dentro = builder.CreateCall(fnContiene, {iterable, actual}, "para_contiene");
            builder.CreateCondBr(builder.CreateICmpNE(dentro, builder.getInt32(0)), c, rFin);
            builder.SetInsertPoint(c);
            builder.CreateStore(builder.CreateLoad(tipoLatValor, actual), itVariable->second);
            entrarBucle(rFin, l);
            genBloque(pa->cuerpo, builder, modulo, variables);
            salirBucle();
            if (!bloqueTerminado(builder)) builder.CreateBr(l);
            builder.SetInsertPoint(l);
            builder.CreateCall(fnSiguiente, {siguiente, iterable, actual});
            builder.CreateStore(builder.CreateLoad(tipoLatValor, siguiente), actual);
            builder.CreateBr(h);
            builder.SetInsertPoint(rFin);
            emitirSacarTemporal(builder, modulo); // siguiente
            builder.CreateBr(bbFin);
        }

        // --- Índice (lista/arreglo/cadena/dic) ---
        builder.SetInsertPoint(bbIdx);
        {
            llvm::Value* lenCelda = builder.CreateAlloca(tipoLatValor, nullptr, "para_len");
            builder.CreateCall(fnLongitud, {lenCelda, iterable});
            llvm::Value* lenDbl = builder.CreateLoad(llvm::Type::getDoubleTy(*contexto_),
                                                     builder.CreateStructGEP(tipoLatValor, lenCelda, 1));
            llvm::Value* lenI64 = builder.CreateFPToUI(lenDbl, llvm::Type::getInt64Ty(*contexto_), "para_len_i64");
            llvm::Value* idx = builder.CreateAlloca(llvm::Type::getInt64Ty(*contexto_), nullptr, "para_i");
            builder.CreateStore(llvm::ConstantInt::get(llvm::Type::getInt64Ty(*contexto_), 0), idx);
            llvm::BasicBlock* h = llvm::BasicBlock::Create(*contexto_, "para_idx_h", fnActualFn);
            llvm::BasicBlock* c = llvm::BasicBlock::Create(*contexto_, "para_idx_c", fnActualFn);
            llvm::BasicBlock* l = llvm::BasicBlock::Create(*contexto_, "para_idx_l", fnActualFn);
            builder.CreateBr(h);
            builder.SetInsertPoint(h);
            llvm::Value* iCur = builder.CreateLoad(llvm::Type::getInt64Ty(*contexto_), idx);
            builder.CreateCondBr(builder.CreateICmpULT(iCur, lenI64), c, bbFin);
            builder.SetInsertPoint(c);
            llvm::Value* idxNum = builder.CreateAlloca(tipoLatValor, nullptr, "para_idx_num");
            llvm::Value* iDbl = builder.CreateUIToFP(iCur, llvm::Type::getDoubleTy(*contexto_));
            builder.CreateCall(fnNum, {idxNum, iDbl});
            builder.CreateCall(fnObtenerIndice, {actual, iterable, idxNum});
            builder.CreateStore(builder.CreateLoad(tipoLatValor, actual), itVariable->second);
            entrarBucle(bbFin, l);
            genBloque(pa->cuerpo, builder, modulo, variables);
            salirBucle();
            if (!bloqueTerminado(builder)) builder.CreateBr(l);
            builder.SetInsertPoint(l);
            builder.CreateStore(builder.CreateAdd(iCur, llvm::ConstantInt::get(llvm::Type::getInt64Ty(*contexto_), 1)), idx);
            builder.CreateBr(h);
        }

        builder.SetInsertPoint(bbFin);
        emitirSacarTemporal(builder, modulo);
        emitirSacarTemporal(builder, modulo);
        return;
    }
    if (auto* re = dynamic_cast<Repetir*>(&s)) {
        llvm::Function* fnActual = builder.GetInsertBlock()->getParent();
        llvm::BasicBlock* bloqueCuerpo =
            llvm::BasicBlock::Create(*contexto_, "repetir_cuerpo", fnActual);
        llvm::BasicBlock* bloqueCondicion =
            llvm::BasicBlock::Create(*contexto_, "repetir_condicion", fnActual);
        llvm::BasicBlock* bloqueSalida =
            llvm::BasicBlock::Create(*contexto_, "repetir_fin", fnActual);

        builder.CreateBr(bloqueCuerpo);
        builder.SetInsertPoint(bloqueCuerpo);
        entrarBucle(bloqueSalida, bloqueCondicion);
        genBloque(re->cuerpo, builder, modulo, variables);
        salirBucle();
        if (!bloqueTerminado(builder)) builder.CreateBr(bloqueCondicion);

        builder.SetInsertPoint(bloqueCondicion);
        llvm::Value* condCelda = genExpr(*re->condicionHasta, builder, modulo, variables);
        llvm::Value* cond = genEsVerdadero(condCelda, builder, modulo);
        // repetir ... hasta condicion  <=>  do { ... } while (!condicion):
        // si la condición ya es verdadera, sale; si no, repite el cuerpo.
        builder.CreateCondBr(cond, bloqueSalida, bloqueCuerpo);

        builder.SetInsertPoint(bloqueSalida);
        return;
    }
    if (dynamic_cast<Romper*>(&s)) {
        // PLAN_HILOS: suelta solo los cerrojos tomados dentro del bucle que
        // se está abandonando; los cerrojos exteriores siguen vigentes.
        emitirLiberarBloqueos(builder, modulo,
                              bloqueosPorBucle_.empty() ? bloqueosActivos_.size()
                                                        : bloqueosPorBucle_.back());
        emitirRecogerNulo(builder, modulo);
        if (!pilaSalidasBucle_.empty()) builder.CreateBr(pilaSalidasBucle_.back());
        // Sin bucle contenedor: no debería ocurrir (analizador semántico ya lo rechaza).
        return;
    }
    if (dynamic_cast<Continuar*>(&s)) {
        // Igual que romper: liberar solo los cerrojos tomados dentro del bucle actual.
        emitirLiberarBloqueos(builder, modulo,
                              bloqueosPorBucle_.empty() ? bloqueosActivos_.size()
                                                        : bloqueosPorBucle_.back());
        emitirRecogerNulo(builder, modulo);
        if (!pilaContinuacionesBucle_.empty()) builder.CreateBr(pilaContinuacionesBucle_.back());
        return;
    }
    if (auto* g = dynamic_cast<IrA*>(&s)) {
        llvm::BasicBlock* destino = bloqueEtiqueta(g->nombre);
        if (destino) {
            builder.CreateBr(destino);
            llvm::Function* fnActual = builder.GetInsertBlock()->getParent();
            llvm::BasicBlock* muerto = llvm::BasicBlock::Create(*contexto_, "muerto_ir_a", fnActual);
            builder.SetInsertPoint(muerto);
        }
        return;
    }
    if (auto* et = dynamic_cast<Etiqueta*>(&s)) {
        llvm::BasicBlock* destino = bloqueEtiqueta(et->nombre);
        if (!destino) return;
        if (!bloqueTerminado(builder)) builder.CreateBr(destino);
        if (destino->getParent()) destino->removeFromParent();
        destino->insertInto(builder.GetInsertBlock()->getParent());
        builder.SetInsertPoint(destino);
        return;
    }
    if (auto* rt = dynamic_cast<Retornar*>(&s)) {
        // PLAN_HILOS: dentro de un trampolín de hilo, retornar significa
        // terminar el hilo; no hay celda de retorno que rellenar.
        if (finTrampolinHilo_) {
            emitirLiberarBloqueos(builder, modulo);
            for (auto& v : rt->valores) {
                llvm::Value* valor = genExpr(*v, builder, modulo, variables);
                (void)valor;
            }
            builder.CreateBr(finTrampolinHilo_);
            return;
        }
        if (!celdaRetorno_) return;  // sin función contenedora: ver Romper.
        emitirLiberarBloqueos(builder, modulo);
        if (rt->valores.empty()) {
            llvm::Function* fnNulo = abi_->declarar(modulo, "lat_nulo");
            builder.CreateCall(fnNulo, {celdaRetorno_});
        } else if (rt->valores.size() == 1) {
            llvm::Value* val = genExpr(*rt->valores[0], builder, modulo, variables);
            if (!val) return;
            builder.CreateStore(builder.CreateLoad(tipoLatValor, val), celdaRetorno_);
        } else {
            // Múltiples valores de retorno (estilo Go): empaquetar en una lista.
            std::vector<llvm::Value*> vals;
            for (auto& v : rt->valores) {
                llvm::Value* val = genExpr(*v, builder, modulo, variables);
                if (!val) return;
                vals.push_back(val);
            }
            llvm::Value* arreglo = empaquetarLatValores(vals, builder, tipoLatValor);
            llvm::Function* fnLista = abi_->declarar(modulo, "lat_lista_de_args");
            builder.CreateCall(fnLista, {celdaRetorno_, builder.getInt64(vals.size()), arreglo});
        }
        emitirRecoger(builder, modulo, celdaRetorno_);
        emitirSacarRaices(builder, modulo);
        builder.CreateRetVoid();
        return;
    }
    // PLAN_FFI.md (F6): "inseguro" es puramente un marcador estático (F4 ya
    // verificó que las llamadas dentro son válidas) -- no genera código
    // propio, solo traduce su cuerpo tal cual. Paridad con
    // GeneradorC::genSentencia(InseguroBloque).
    if (auto* ib = dynamic_cast<InseguroBloque*>(&s)) {
        genBloque(ib->cuerpo, builder, modulo, variables);
        return;
    }
    // PLAN_HILOS.md: paridad con GeneradorC::genSentencia para hilo/esperar/
    // bloquear. El marco de raíces del creador ya está publicado, así que el
    // manejar y el cerrojo quedan vivos mientras el hilo arranca.
    if (auto* h = dynamic_cast<HiloDef*>(&s)) {
        genHilo(*h, builder, modulo, variables);
        return;
    }
    if (auto* e = dynamic_cast<Esperar*>(&s)) {
        llvm::Function* fnEsperar = abi_->declarar(modulo, "lat_hilo_esperar");
        llvm::Value* celda = genExpr(*e->hilo, builder, modulo, variables);
        builder.CreateCall(fnEsperar, {celda});
        return;
    }
    if (auto* bl = dynamic_cast<Bloquear*>(&s)) {
        llvm::Function* fnEntrar = abi_->declarar(modulo, "lat_hilo_entrar");
        llvm::Function* fnSalir = abi_->declarar(modulo, "lat_hilo_salir");
        llvm::Value* celda = genExpr(*bl->cerrojo, builder, modulo, variables);
        builder.CreateCall(fnEntrar, {celda});
        bloqueosActivos_.push_back(celda);
        genBloque(bl->cuerpo, builder, modulo, variables);
        bloqueosActivos_.pop_back();
        if (!bloqueTerminado(builder)) builder.CreateCall(fnSalir, {celda});
        return;
    }
    if (auto* ln = dynamic_cast<Lanzar*>(&s)) {
        llvm::Value* excepcion = genExpr(*ln->excepcion, builder, modulo, variables);
        if (!excepcion) return;
        llvm::Function* fnLanzar = abi_->declarar(modulo, "lat_lanzar");
        builder.CreateCall(fnLanzar, {excepcion});
        return;
    }
    if (auto* ia = dynamic_cast<IntentarAtrapar*>(&s)) {
        llvm::Function* fnPush = abi_->declarar(modulo, "lat_intentar_push");
        llvm::Function* fnPop = abi_->declarar(modulo, "lat_intentar_pop");
        llvm::Function* fnObtener = abi_->declarar(modulo, "lat_obtener_excepcion");
        llvm::Function* fnSetjmp = abi_->declararSetjmp(modulo);
        const llvm::GlobalVariable* bufferOrigen =
            abi_->moduloOrigen().getGlobalVariable("g_excepcion_buf");
        if (!fnPush || !fnPop || !fnObtener || !fnSetjmp || !bufferOrigen)
            llvm::report_fatal_error("El ABI del runtime no contiene el soporte de excepciones");

        llvm::GlobalVariable* buffer = modulo.getGlobalVariable("g_excepcion_buf");
        if (!buffer) {
            buffer = new llvm::GlobalVariable(
                modulo, bufferOrigen->getValueType(), false,
                llvm::GlobalValue::ExternalLinkage, nullptr, "g_excepcion_buf");
            buffer->setAlignment(bufferOrigen->getAlign());
        }

        llvm::Value* indice = builder.CreateCall(fnPush, {}, "excepcion_indice");
        llvm::Value* indices[] = {builder.getInt32(0), indice};
        llvm::Value* bufferSalto =
            builder.CreateInBoundsGEP(buffer->getValueType(), buffer, indices, "excepcion_buffer");
        // La aridad real de setjmp la dicta el CRT: MSVC declara
        // _setjmp(jmp_buf, frame_info) y glibc __sigsetjmp(jmp_buf, savemask).
        // emitirSetjmp reproduce desde el probe del ABI los argumentos que
        // acompañan al buffer en vez de asumir uno solo.
        llvm::Value* resultadoSetjmp = abi_->emitirSetjmp(builder, modulo, bufferSalto);
        if (!resultadoSetjmp)
            llvm::report_fatal_error("El ABI del runtime no contiene el soporte de excepciones");

        llvm::Function* fnActual = builder.GetInsertBlock()->getParent();
        llvm::BasicBlock* bloqueIntento =
            llvm::BasicBlock::Create(*contexto_, "intentar_normal", fnActual);
        llvm::BasicBlock* bloqueCaptura =
            llvm::BasicBlock::Create(*contexto_, "intentar_excepcion", fnActual);
        llvm::BasicBlock* bloqueCapturasFin =
            llvm::BasicBlock::Create(*contexto_, "atrapar_fin", fnActual);
        llvm::BasicBlock* bloqueMerge =
            llvm::BasicBlock::Create(*contexto_, "intentar_fin", fnActual);
        builder.CreateCondBr(builder.CreateICmpEQ(resultadoSetjmp, builder.getInt32(0)),
                             bloqueIntento, bloqueCaptura);

        builder.SetInsertPoint(bloqueIntento);
        genBloque(ia->intento, builder, modulo, variables);
        if (!bloqueTerminado(builder)) builder.CreateBr(bloqueMerge);

        builder.SetInsertPoint(bloqueCaptura);
        llvm::Value* celdaExcepcion =
            builder.CreateAlloca(tipoLatValor, nullptr, "excepcion_valor");
        builder.CreateCall(fnObtener, {celdaExcepcion});
        emitirTemporal(builder, modulo, celdaExcepcion);

        llvm::BasicBlock* bloqueSiguiente = builder.GetInsertBlock();
        for (const RamaAtrapar& captura : ia->capturas) {
            builder.SetInsertPoint(bloqueSiguiente);
            llvm::Value* coincide = builder.getInt1(true);
            if (!captura.tipoClase.empty()) {
                llvm::Value* tagPtr =
                    builder.CreateStructGEP(tipoLatValor, celdaExcepcion, 0, "excepcion_tipo_ptr");
                llvm::Value* tag = builder.CreateLoad(builder.getInt32Ty(), tagPtr, "excepcion_tipo");
                llvm::Value* esObjeto =
                    builder.CreateICmpEQ(tag, builder.getInt32(LAT_OBJETO), "excepcion_es_objeto");
                llvm::Function* fnEsInstancia =
                    abi_->declarar(modulo, "lat_obj_es_instancia");
                llvm::Value* nombreClase = builder.CreateGlobalStringPtr(
                    captura.tipoClase, "excepcion_clase", 0, &modulo);
                llvm::Value* instancia =
                    builder.CreateCall(fnEsInstancia, {celdaExcepcion, nombreClase},
                                       "excepcion_instancia");
                coincide = builder.CreateAnd(
                    esObjeto,
                    builder.CreateICmpNE(instancia, builder.getInt32(0)),
                    "excepcion_coincide");
            }

            llvm::BasicBlock* bloqueCuerpo =
                llvm::BasicBlock::Create(*contexto_, "atrapar_cuerpo", fnActual);
            llvm::BasicBlock* bloqueNoCoincide =
                llvm::BasicBlock::Create(*contexto_, "atrapar_siguiente", fnActual);
            builder.CreateCondBr(coincide, bloqueCuerpo, bloqueNoCoincide);

            builder.SetInsertPoint(bloqueCuerpo);
            llvm::Value* celdaCaptura =
                builder.CreateAlloca(tipoLatValor, nullptr, "captura_" + captura.variable);
            builder.CreateStore(builder.CreateLoad(tipoLatValor, celdaExcepcion), celdaCaptura);
            auto variablesCaptura = variables;
            variablesCaptura[captura.variable] = celdaCaptura;
            genBloque(captura.cuerpo, builder, modulo, variablesCaptura);
            if (!bloqueTerminado(builder)) builder.CreateBr(bloqueCapturasFin);

            bloqueSiguiente = bloqueNoCoincide;
        }

        builder.SetInsertPoint(bloqueSiguiente);
        builder.CreateBr(bloqueCapturasFin);
        builder.SetInsertPoint(bloqueCapturasFin);
        emitirSacarTemporal(builder, modulo);
        builder.CreateBr(bloqueMerge);

        builder.SetInsertPoint(bloqueMerge);
        builder.CreateCall(fnPop, {});
        if (!ia->finalmente.empty()) genBloque(ia->finalmente, builder, modulo, variables);
        return;
    }
    if (auto* b = dynamic_cast<LlamadaBase*>(&s)) {
        // (Fase L8) base(args...) -- solo válida dentro de un constructor.
        // Empaqueta "este" + los argumentos evaluados en un array contiguo
        // (misma convención que NuevoExpr) y llama al constructor de
        // actualPadre_ si existe uno -- paridad exacta con
        // GeneradorC::genSentencia(LlamadaBase).
        auto itEste = variables.find("este");
        llvm::Value* celdaEste = itEste != variables.end() ? itEste->second : nullptr;

        MetodoDef* padreCtor = nullptr;
        if (!actualPadre_.empty()) {
            auto itPadre = clases_.find(actualPadre_);
            if (itPadre != clases_.end()) {
                for (MetodoDef& m : itPadre->second->metodos) {
                    if (m.esConstructor) {
                        padreCtor = &m;
                        break;
                    }
                }
            }
        }
        size_t nParams = padreCtor ? padreCtor->parametros.size() : b->argumentos.size();
        if (nParams < b->argumentos.size()) nParams = b->argumentos.size();
        size_t nargsTotal = nParams + 1;
        llvm::Value* argsArr = builder.CreateAlloca(tipoLatValor, builder.getInt64(nargsTotal), "base_args");
        llvm::Value* slot0 = builder.CreateGEP(tipoLatValor, argsArr, builder.getInt64(0), "base_arg0");
        if (celdaEste) {
            builder.CreateStore(builder.CreateLoad(tipoLatValor, celdaEste), slot0);
        } else {
            llvm::Function* fnNulo = abi_->declarar(modulo, "lat_nulo");
            builder.CreateCall(fnNulo, {slot0});
        }
        for (size_t i = 0; i < nParams; i++) {
            llvm::Value* v;
            if (i < b->argumentos.size()) {
                v = genExpr(*b->argumentos[i], builder, modulo, variables);
            } else if (padreCtor && padreCtor->parametros[i].valorDefecto) {
                v = genExpr(*padreCtor->parametros[i].valorDefecto, builder, modulo, variables);
            } else {
                v = builder.CreateAlloca(tipoLatValor, nullptr, "base_arg_nulo");
                llvm::Function* fnNulo = abi_->declarar(modulo, "lat_nulo");
                if (!fnNulo) return;
                builder.CreateCall(fnNulo, {v});
            }
            if (!v) return;
            llvm::Value* slot = builder.CreateGEP(tipoLatValor, argsArr, builder.getInt64(i + 1), "base_arg");
            builder.CreateStore(builder.CreateLoad(tipoLatValor, v), slot);
        }

        if (padreCtor) {
            llvm::Function* fnPadreCtor = declararMetodo(actualPadre_, *padreCtor, modulo);
            llvm::Value* celdaRet = builder.CreateAlloca(tipoLatValor, nullptr, "base_ret");
            builder.CreateCall(fnPadreCtor, {celdaRet, builder.getInt32((int)nargsTotal), argsArr});
        }
        // Sin constructor de clase base que ejecutar: no hay nada seguro
        // que emitir (paridad con el comentario que deja GeneradorC en ese
        // caso).
        return;
    }
    // Incluir/FuncionDef/ClaseDef/EstructuraDef/InterfazDef/ExternoBloque
    // (declaraciones de nivel superior): no se traducen aquí --
    // FuncionDef/ClaseDef/EstructuraDef/InterfazDef las traducen
    // genFuncion/genClase/genEstructura/genInterfaz, siempre desde fuera de
    // un bloque, y ExternoBloque ya se recolectó en recolectarExterno/
    // generar() (PLAN_FFI.md F6) -- igual que GeneradorC::genSentencia.
}

llvm::Function* GeneradorLLVM::declararFuncion(FuncionDef& f, llvm::Module& modulo, bool externa) {
    auto it = funciones_.find(f.nombre);
    if (it != funciones_.end()) return it->second.fn;

    llvm::PointerType* tipoPuntero = llvm::PointerType::get(*contexto_, /*AddressSpace=*/0);
    std::vector<llvm::Type*> tipos{tipoPuntero};  // celda de retorno (sret)
    for (size_t i = 0; i < f.parametros.size(); i++) tipos.push_back(tipoPuntero);
    if (f.variadico) tipos.push_back(tipoPuntero);  // "lat_resto", ya empaquetada por el llamador
    llvm::FunctionType* tipoFn =
        llvm::FunctionType::get(llvm::Type::getVoidTy(*contexto_), tipos, /*isVarArg=*/false);

    // (R3) En modo REPL todo es externo: una definicion nueva debe quedar
    // visible para celdas posteriores y una ya materializada 'externa' se
    // declara sin cuerpo.
    llvm::GlobalValue::LinkageTypes enlace =
        (modoRepl_ || externa) ? llvm::GlobalValue::ExternalLinkage
                               : llvm::GlobalValue::InternalLinkage;
    llvm::Function* fn = llvm::Function::Create(
        tipoFn, enlace, "lat_fn_" + f.nombre, &modulo);
    fn->addParamAttr(0, llvm::Attribute::getWithStructRetType(*contexto_, abi_->tipoLatValor()));

    InfoFuncionUsuario info;
    info.fn = fn;
    info.numParametros = f.parametros.size();
    info.variadico = f.variadico;
    for (const auto& p : f.parametros) info.valoresDefecto.push_back(p.valorDefecto);
    funciones_[f.nombre] = std::move(info);
    return fn;
}

void GeneradorLLVM::genFuncion(FuncionDef& f, llvm::Module& modulo) {
    llvm::Function* fn = declararFuncion(f, modulo);
    if (!fn->empty()) return;  // ya se generó el cuerpo (llamada repetida).
    etiquetasBloques_.clear();
    funcionEtiquetas_ = fn;

    llvm::StructType* tipoLatValor = abi_->tipoLatValor();
    llvm::IRBuilder<> builder(*contexto_);
    llvm::BasicBlock* entrada = llvm::BasicBlock::Create(*contexto_, "entrada", fn);
    builder.SetInsertPoint(entrada);

    auto argumento = fn->arg_begin();
    llvm::Value* celdaRetorno = &*argumento++;

    // Cada parámetro entrante se copia a una celda local fresca -- nunca se
    // reutiliza el puntero recibido como celda de la variable (ver
    // comentario de esta función en compiler_llvm.h): el llamador puede
    // pasar el puntero de su propia variable, y Latino tiene semántica de
    // paso por valor.
    //
    // Arranca con una copia de globales_ (hallazgo real, ver
    // compiler_llvm.h) para que un nombre libre (nunca asignado dentro de
    // este cuerpo) resuelva a la celda global real -- los parámetros y
    // locales que se agregan después SOBRESCRIBEN por nombre (asignación
    // directa, nunca `.insert()`, que no pisa una clave existente), para
    // que un parámetro/local con el mismo nombre que una global la oculte
    // dentro de esta función sin mutarla, igual que AnalizadorSemantico ya
    // exige con su pila de ámbitos.
    std::unordered_map<std::string, llvm::Value*> variables = globales_;
    for (size_t i = 0; i < f.parametros.size(); i++, ++argumento) {
        llvm::Value* celda;
        if (f.parametros[i].esReferencia) {
            // Paso por referencia: la celda es directamente la del llamador
            // (el puntero entrante), así lecturas/escrituras aliasan la
            // variable original. No se alloca ni se copia.
            celda = &*argumento;
        } else {
            celda = builder.CreateAlloca(tipoLatValor, nullptr, "v_" + f.parametros[i].nombre);
            builder.CreateStore(builder.CreateLoad(tipoLatValor, &*argumento), celda);
        }
        variables[f.parametros[i].nombre] = celda;
    }
    if (f.variadico) {
        llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "v_lat_resto");
        builder.CreateStore(builder.CreateLoad(tipoLatValor, &*argumento), celda);
        variables["lat_resto"] = celda;
    }

    std::set<std::string> excluir;
    for (const auto& p : f.parametros) excluir.insert(p.nombre);
    if (f.variadico) excluir.insert("lat_resto");
    excluir.insert(globalesExplicitos_.begin(), globalesExplicitos_.end());

    std::set<std::string> nombresLocales;
    recolectarVariables(f.cuerpo, nombresLocales, excluir);
    auto locales = declararLocales(nombresLocales, builder, modulo);
    for (auto& [nombre, celda] : locales) variables[nombre] = celda;  // sobrescribe, ver arriba

    // PLAN_PERF: publicar todas las celdas vivas de esta invocación. Se
    // incluyen las globales aunque estén sombreadas por un parámetro/local:
    // una global puede ser la única referencia a un objeto.
    std::vector<llvm::Value*> raices;
    for (auto& [nombre, celda] : globales_) raices.push_back(celda);
    for (auto& [nombre, celda] : variables) raices.push_back(celda);
    emitirMarcoRaices(builder, modulo, raices);

    // Chequeos de tipo de parámetros anotados (tipado gradual, Fase 27) --
    // paridad con GeneradorC::genFuncion. PLAN_GENERICOS.md: un parámetro
    // tipado con el nombre de un genérico de 'f' (erasure) nunca recibe
    // chequeo, sea cual sea el bound declarado (los bounds son solo
    // estáticos) -- ver el comentario equivalente en GeneradorC::genFuncion.
    std::set<std::string> genericosFn;
    for (const auto& g : f.genericos) genericosFn.insert(g.nombre);
    for (const auto& p : f.parametros) {
        if (p.tipo == TipoAnotado::Ninguno) continue;
        if (p.tipo == TipoAnotado::Objeto && genericosFn.count(p.tipoClase)) continue;
        llvm::Function* fnVerificar = abi_->declarar(modulo, "lat_verificar_tipo");
        llvm::Value* celdaParam = variables[p.nombre];
        llvm::Value* nombreC = builder.CreateGlobalStringPtr(p.nombre, "nombre_param", 0, &modulo);
        llvm::Value* verificado = builder.CreateAlloca(tipoLatValor, nullptr, "param_verificado");
        builder.CreateCall(fnVerificar, {verificado, celdaParam,
                                         builder.getInt32(tipoAnotadoALatTipo(p.tipo)), nombreC,
                                         builder.getInt32(f.linea)});
        builder.CreateStore(builder.CreateLoad(tipoLatValor, verificado), celdaParam);
    }

    llvm::Value* anteriorRetorno = celdaRetorno_;
    celdaRetorno_ = celdaRetorno;
    genBloque(f.cuerpo, builder, modulo, variables);
    if (!bloqueTerminado(builder)) {
        // Retornar nulo implícito al final -- igual que GeneradorC::genFuncion,
        // que siempre emite "return lat_nulo();" tras el cuerpo.
        llvm::Function* fnNulo = abi_->declarar(modulo, "lat_nulo");
        builder.CreateCall(fnNulo, {celdaRetorno});
        emitirRecoger(builder, modulo, celdaRetorno);
        emitirSacarRaices(builder, modulo);
        builder.CreateRetVoid();
    }
    celdaRetorno_ = anteriorRetorno;
}

void GeneradorLLVM::recolectarAnonimasLista(const ListaSent& cuerpo) {
    for (const auto& sentencia : cuerpo)
        recolectarAnonimasEnSentencia(sentencia.get());
}

void GeneradorLLVM::recolectarAnonimas(Programa& programa) {
    anonimas_.clear();
    indicesAnonimas_.clear();
    funcionesAnonimas_.clear();
    for (const auto& sentencia : programa.sentencias)
        recolectarAnonimasEnSentencia(sentencia.get());
}

void GeneradorLLVM::recolectarAnonimasEnSentencia(Sentencia* s) {
    if (!s) return;
    if (auto* a = dynamic_cast<Asignacion*>(s)) {
        for (auto& valor : a->valores) recolectarAnonimasEnExpresion(valor.get());
        for (auto& destino : a->destinos) recolectarAnonimasEnExpresion(destino.get());
    } else if (auto* es = dynamic_cast<ExprSentencia*>(s)) {
        recolectarAnonimasEnExpresion(es->expr.get());
    } else if (auto* si = dynamic_cast<Si*>(s)) {
        recolectarAnonimasEnExpresion(si->condicion.get());
        recolectarAnonimasLista(si->entonces);
        for (auto& rama : si->osis) {
            recolectarAnonimasEnExpresion(rama.condicion.get());
            recolectarAnonimasLista(rama.cuerpo);
        }
        if (si->tieneSino) recolectarAnonimasLista(si->sino);
    } else if (auto* el = dynamic_cast<Elegir*>(s)) {
        recolectarAnonimasEnExpresion(el->opcion.get());
        for (auto& caso : el->casos) {
            for (auto& valor : caso.valores)
                recolectarAnonimasEnExpresion(valor.get());
            recolectarAnonimasLista(caso.cuerpo);
        }
        if (el->tieneDefecto) recolectarAnonimasLista(el->defecto);
    } else if (auto* de = dynamic_cast<Desde*>(s)) {
        recolectarAnonimasEnSentencia(de->inicio.get());
        recolectarAnonimasEnExpresion(de->condicion.get());
        recolectarAnonimasEnSentencia(de->incremento.get());
        recolectarAnonimasLista(de->cuerpo);
    } else if (auto* pa = dynamic_cast<Para*>(s)) {
        recolectarAnonimasEnExpresion(pa->iterable.get());
        recolectarAnonimasLista(pa->cuerpo);
    } else if (auto* mi = dynamic_cast<Mientras*>(s)) {
        recolectarAnonimasEnExpresion(mi->condicion.get());
        recolectarAnonimasLista(mi->cuerpo);
    } else if (auto* re = dynamic_cast<Repetir*>(s)) {
        recolectarAnonimasLista(re->cuerpo);
        recolectarAnonimasEnExpresion(re->condicionHasta.get());
    } else if (auto* rt = dynamic_cast<Retornar*>(s)) {
        for (auto& v : rt->valores)
            recolectarAnonimasEnExpresion(v.get());
    } else if (auto* inseguro = dynamic_cast<InseguroBloque*>(s)) {
        recolectarAnonimasLista(inseguro->cuerpo);
    } else if (auto* h = dynamic_cast<HiloDef*>(s)) {
        registrarAnonima(h->cuerpo.get());
        if (h->cuerpo) cuerposHilo_.insert(h->cuerpo.get());
    } else if (auto* es = dynamic_cast<Esperar*>(s)) {
        recolectarAnonimasEnExpresion(es->hilo.get());
    } else if (auto* bl = dynamic_cast<Bloquear*>(s)) {
        recolectarAnonimasEnExpresion(bl->cerrojo.get());
        recolectarAnonimasLista(bl->cuerpo);
    } else if (auto* f = dynamic_cast<FuncionDef*>(s)) {
        recolectarAnonimasLista(f->cuerpo);
    } else if (auto* c = dynamic_cast<ClaseDef*>(s)) {
        for (const CampoDef& campo : c->campos) recolectarAnonimasEnExpresion(campo.valorDefecto.get());
        for (const MetodoDef& metodo : c->metodos) recolectarAnonimasLista(metodo.cuerpo);
    } else if (auto* e = dynamic_cast<EstructuraDef*>(s)) {
        for (const CampoDef& campo : e->campos) recolectarAnonimasEnExpresion(campo.valorDefecto.get());
        for (const MetodoDef& metodo : e->metodos) recolectarAnonimasLista(metodo.cuerpo);
    } else if (auto* base = dynamic_cast<LlamadaBase*>(s)) {
        for (auto& argumento : base->argumentos) recolectarAnonimasEnExpresion(argumento.get());
    }
}

void GeneradorLLVM::registrarAnonima(FuncionAnonima* f) {
    if (!f || indicesAnonimas_.count(f)) return;
    indicesAnonimas_.emplace(f, anonimas_.size());
    anonimas_.push_back(f);
    recolectarAnonimasLista(f->cuerpo);
}

void GeneradorLLVM::recolectarAnonimasEnExpresion(Expresion* e) {
    if (!e) return;
    if (auto* anonima = dynamic_cast<FuncionAnonima*>(e)) {
        registrarAnonima(anonima);
    } else if (auto* b = dynamic_cast<Binaria*>(e)) {
        recolectarAnonimasEnExpresion(b->izq.get());
        recolectarAnonimasEnExpresion(b->der.get());
    } else if (auto* u = dynamic_cast<Unaria*>(e)) {
        recolectarAnonimasEnExpresion(u->operando.get());
    } else if (auto* p = dynamic_cast<PostOperador*>(e)) {
        recolectarAnonimasEnExpresion(p->operando.get());
    } else if (auto* t = dynamic_cast<Ternaria*>(e)) {
        recolectarAnonimasEnExpresion(t->condicion.get());
        recolectarAnonimasEnExpresion(t->siCierto.get());
        recolectarAnonimasEnExpresion(t->siFalso.get());
    } else if (auto* ai = dynamic_cast<AccesoIndice*>(e)) {
        recolectarAnonimasEnExpresion(ai->objeto.get());
        recolectarAnonimasEnExpresion(ai->indice.get());
    } else if (auto* am = dynamic_cast<AccesoMiembro*>(e)) {
        recolectarAnonimasEnExpresion(am->objeto.get());
    } else if (auto* llamada = dynamic_cast<Llamada*>(e)) {
        recolectarAnonimasEnExpresion(llamada->destino.get());
        for (auto& argumento : llamada->argumentos) recolectarAnonimasEnExpresion(argumento.get());
    } else if (auto* lista = dynamic_cast<ListaLiteral*>(e)) {
        for (auto& elemento : lista->elementos) recolectarAnonimasEnExpresion(elemento.get());
    } else if (auto* dic = dynamic_cast<DiccionarioLiteral*>(e)) {
        for (auto& par : dic->pares) {
            recolectarAnonimasEnExpresion(par.clave.get());
            recolectarAnonimasEnExpresion(par.valor.get());
        }
    } else if (auto* nuevo = dynamic_cast<NuevoExpr*>(e)) {
        for (auto& argumento : nuevo->argumentos) recolectarAnonimasEnExpresion(argumento.get());
    } else if (auto* es = dynamic_cast<EsExpr*>(e)) {
        recolectarAnonimasEnExpresion(es->objeto.get());
    }
}

llvm::Function* GeneradorLLVM::declararFuncionAnonima(FuncionAnonima& f, llvm::Module& modulo) {
    auto existente = funcionesAnonimas_.find(&f);
    if (existente != funcionesAnonimas_.end()) return existente->second;

    auto indice = indicesAnonimas_.find(&f);
    if (indice == indicesAnonimas_.end()) return nullptr;

    llvm::PointerType* tipoPuntero = llvm::PointerType::get(*contexto_, 0);
    llvm::FunctionType* tipoFuncion =
        llvm::FunctionType::get(llvm::Type::getVoidTy(*contexto_),
                                {tipoPuntero, llvm::Type::getInt32Ty(*contexto_), tipoPuntero}, false);
    llvm::Function* fn = llvm::Function::Create(
        tipoFuncion, llvm::Function::InternalLinkage,
        prefijoSimbolos_ + "lat_fn_anon_" + std::to_string(indice->second), &modulo);
    fn->addParamAttr(0, llvm::Attribute::getWithStructRetType(*contexto_, abi_->tipoLatValor()));
    funcionesAnonimas_[&f] = fn;
    return fn;
}

void GeneradorLLVM::genFuncionAnonima(FuncionAnonima& f, llvm::Module& modulo) {
    llvm::Function* fn = declararFuncionAnonima(f, modulo);
    if (!fn || !fn->empty()) return;

    llvm::StructType* tipoLatValor = abi_->tipoLatValor();
    llvm::IRBuilder<> builder(*contexto_);
    llvm::BasicBlock* entrada = llvm::BasicBlock::Create(*contexto_, "entrada", fn);
    builder.SetInsertPoint(entrada);

    auto argumento = fn->arg_begin();
    llvm::Value* celdaRetorno = &*argumento++;
    llvm::Value* nargs = &*argumento++;
    llvm::Value* args = &*argumento;
    std::unordered_map<std::string, llvm::Value*> variables = globales_;

    auto cargarParametro = [&](const std::string& nombre, size_t indice) {
        llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "v_" + nombre);
        variables[nombre] = celda;

        llvm::BasicBlock* bloquePresente =
            llvm::BasicBlock::Create(*contexto_, "param_presente", fn);
        llvm::BasicBlock* bloqueAusente = llvm::BasicBlock::Create(*contexto_, "param_ausente", fn);
        llvm::BasicBlock* bloqueContinuar = llvm::BasicBlock::Create(*contexto_, "param_fin", fn);
        llvm::Value* existe = builder.CreateICmpSGT(nargs, builder.getInt32(static_cast<int>(indice)));
        builder.CreateCondBr(existe, bloquePresente, bloqueAusente);

        builder.SetInsertPoint(bloquePresente);
        llvm::Value* slot = builder.CreateGEP(tipoLatValor, args, builder.getInt64(indice), "arg_slot");
        builder.CreateStore(builder.CreateLoad(tipoLatValor, slot), celda);
        builder.CreateBr(bloqueContinuar);

        builder.SetInsertPoint(bloqueAusente);
        llvm::Function* fnNulo = abi_->declarar(modulo, "lat_nulo");
        if (!fnNulo) return;
        builder.CreateCall(fnNulo, {celda});
        builder.CreateBr(bloqueContinuar);

        builder.SetInsertPoint(bloqueContinuar);
    };

    for (size_t i = 0; i < f.parametros.size(); ++i)
        cargarParametro(f.parametros[i].nombre, i);
    if (f.variadico) {
        const size_t nFijos = f.parametros.size();
        llvm::Value* celdaResto = builder.CreateAlloca(tipoLatValor, nullptr, "v_lat_resto");
        variables["lat_resto"] = celdaResto;

        llvm::BasicBlock* bloqueResto =
            llvm::BasicBlock::Create(*contexto_, "varargs_presentes", fn);
        llvm::BasicBlock* bloqueVacio = llvm::BasicBlock::Create(*contexto_, "varargs_vacios", fn);
        llvm::BasicBlock* bloqueRestoFin = llvm::BasicBlock::Create(*contexto_, "varargs_fin", fn);
        llvm::Value* hayResto = builder.CreateICmpSGT(nargs, builder.getInt32(static_cast<int>(nFijos)));
        builder.CreateCondBr(hayResto, bloqueResto, bloqueVacio);

        llvm::Function* fnListaDe = abi_->declarar(modulo, "lat_lista_de_args");
        if (!fnListaDe) return;
        builder.SetInsertPoint(bloqueResto);
        llvm::Value* cantidadResto =
            builder.CreateSub(nargs, builder.getInt32(static_cast<int>(nFijos)), "nargs_resto");
        llvm::Value* datosResto =
            builder.CreateGEP(tipoLatValor, args, builder.getInt64(nFijos), "args_resto");
        llvm::Value* lista = builder.CreateAlloca(tipoLatValor, nullptr, "lista_resto");
        builder.CreateCall(fnListaDe, {lista, builder.CreateZExt(cantidadResto, builder.getInt64Ty()),
                                       datosResto});
        builder.CreateStore(builder.CreateLoad(tipoLatValor, lista), celdaResto);
        builder.CreateBr(bloqueRestoFin);

        builder.SetInsertPoint(bloqueVacio);
        llvm::Value* listaVacia = builder.CreateAlloca(tipoLatValor, nullptr, "lista_resto_vacia");
        llvm::PointerType* tipoPuntero = llvm::PointerType::get(*contexto_, 0);
        builder.CreateCall(fnListaDe, {listaVacia, builder.getInt64(0),
                                       llvm::ConstantPointerNull::get(tipoPuntero)});
        builder.CreateStore(builder.CreateLoad(tipoLatValor, listaVacia), celdaResto);
        builder.CreateBr(bloqueRestoFin);
        builder.SetInsertPoint(bloqueRestoFin);
    }

    std::set<std::string> excluir;
    for (const auto& p : f.parametros) excluir.insert(p.nombre);
    if (f.variadico) excluir.insert("lat_resto");
    excluir.insert(globalesExplicitos_.begin(), globalesExplicitos_.end());

    std::set<std::string> nombresLocales;
    recolectarVariables(f.cuerpo, nombresLocales, excluir);
    auto locales = declararLocales(nombresLocales, builder, modulo);
    for (auto& [nombre, celda] : locales) variables[nombre] = celda;

    std::vector<llvm::Value*> raices;
    for (auto& [nombre, celda] : globales_) raices.push_back(celda);
    for (auto& [nombre, celda] : variables) raices.push_back(celda);
    emitirMarcoRaices(builder, modulo, raices);

    // Los defaults de una anónima se evalúan en el callee (convención
    // nargs/args), ya con el marco de raíces activo.
    for (size_t i = 0; i < f.parametros.size(); ++i) {
        const ParamFuncion& p = f.parametros[i];
        if (!p.valorDefecto) continue;
        llvm::Value* celda = variables[p.nombre];
        llvm::BasicBlock* bloquePresente =
            llvm::BasicBlock::Create(*contexto_, "anon_defecto_presente", fn);
        llvm::BasicBlock* bloqueAusente =
            llvm::BasicBlock::Create(*contexto_, "anon_defecto_ausente", fn);
        llvm::BasicBlock* bloqueFin =
            llvm::BasicBlock::Create(*contexto_, "anon_defecto_fin", fn);
        llvm::Value* cond = builder.CreateICmpSGT(nargs, builder.getInt32((int)i),
                                                  "hay_argumento");
        builder.CreateCondBr(cond, bloquePresente, bloqueAusente);

        builder.SetInsertPoint(bloqueAusente);
        llvm::Value* defecto = genExpr(*p.valorDefecto, builder, modulo, variables);
        if (!defecto) return;
        builder.CreateStore(builder.CreateLoad(tipoLatValor, defecto), celda);
        builder.CreateBr(bloqueFin);

        builder.SetInsertPoint(bloquePresente);
        builder.CreateBr(bloqueFin);
        builder.SetInsertPoint(bloqueFin);
    }

    for (const auto& p : f.parametros) {
        if (p.tipo == TipoAnotado::Ninguno) continue;
        llvm::Function* fnVerificar = abi_->declarar(modulo, "lat_verificar_tipo");
        if (!fnVerificar) return;
        llvm::Value* celdaParam = variables[p.nombre];
        llvm::Value* nombreC = builder.CreateGlobalStringPtr(p.nombre, "nombre_param", 0, &modulo);
        llvm::Value* verificado = builder.CreateAlloca(tipoLatValor, nullptr, "param_verificado");
        builder.CreateCall(fnVerificar, {verificado, celdaParam,
                                         builder.getInt32(tipoAnotadoALatTipo(p.tipo)), nombreC,
                                         builder.getInt32(f.linea)});
        builder.CreateStore(builder.CreateLoad(tipoLatValor, verificado), celdaParam);
    }

    llvm::Value* anteriorRetorno = celdaRetorno_;
    celdaRetorno_ = celdaRetorno;
    genBloque(f.cuerpo, builder, modulo, variables);
    if (!bloqueTerminado(builder)) {
        llvm::Function* fnNulo = abi_->declarar(modulo, "lat_nulo");
        if (!fnNulo) {
            emitirSacarRaices(builder, modulo);
            celdaRetorno_ = anteriorRetorno;
            return;
        }
        builder.CreateCall(fnNulo, {celdaRetorno});
        emitirRecoger(builder, modulo, celdaRetorno);
        emitirSacarRaices(builder, modulo);
        builder.CreateRetVoid();
    }
    celdaRetorno_ = anteriorRetorno;
}

llvm::Function* GeneradorLLVM::declararTrampolinHilo(FuncionAnonima& f, llvm::Module& modulo) {
    auto existente = trampolinesHilo_.find(&f);
    if (existente != trampolinesHilo_.end()) return existente->second;
    auto indice = indicesAnonimas_.find(&f);
    if (indice == indicesAnonimas_.end()) return nullptr;
    auto* tipoPuntero = llvm::PointerType::get(*contexto_, 0);
    auto* fn = llvm::Function::Create(
        llvm::FunctionType::get(tipoPuntero, {tipoPuntero}, false),
        llvm::Function::InternalLinkage,
        prefijoSimbolos_ + "lat_hilo_tramp_" + std::to_string(indice->second), &modulo);
    trampolinesHilo_[&f] = fn;
    return fn;
}

void GeneradorLLVM::genTrampolinHilo(FuncionAnonima& f, llvm::Module& modulo) {
    llvm::Function* fn = declararTrampolinHilo(f, modulo);
    if (!fn || !fn->empty()) return;

    llvm::StructType* tipoLatValor = abi_->tipoLatValor();
    llvm::IRBuilder<> builder(*contexto_);
    llvm::BasicBlock* entrada = llvm::BasicBlock::Create(*contexto_, "entrada", fn);
    builder.SetInsertPoint(entrada);

    llvm::Value* argsHilo = fn->getArg(0);
    auto* tipoPuntero = llvm::PointerType::get(*contexto_, 0);
    const llvm::DataLayout& dl = abi_->moduloOrigen().getDataLayout();
    llvm::Value* ptrArgs = builder.CreateGEP(
        llvm::Type::getInt8Ty(*contexto_), argsHilo,
        builder.getInt64(latHiloArgsOffsetArgs(dl, *contexto_)), "args_latino_ptr");
    llvm::Value* args = builder.CreateLoad(tipoPuntero,
        builder.CreateBitCast(ptrArgs, tipoPuntero->getPointerTo()), "args_latino");

    std::unordered_map<std::string, llvm::Value*> variables = globales_;
    for (size_t i = 0; i < f.parametros.size(); ++i) {
        llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "v_" + f.parametros[i].nombre);
        llvm::Value* slot = builder.CreateGEP(tipoLatValor, args, builder.getInt64(i), "arg_slot");
        builder.CreateStore(builder.CreateLoad(tipoLatValor, slot), celda);
        variables[f.parametros[i].nombre] = celda;
    }
    std::set<std::string> excluir;
    for (const auto& p : f.parametros) excluir.insert(p.nombre);
    for (const auto& [nombre, celda] : globales_) excluir.insert(nombre);
    std::set<std::string> nombresLocales;
    recolectarVariables(f.cuerpo, nombresLocales, excluir);
    auto locales = declararLocales(nombresLocales, builder, modulo);
    for (auto& [nombre, celda] : locales) variables[nombre] = celda;

    std::vector<llvm::Value*> raices;
    for (auto& [nombre, celda] : variables) raices.push_back(celda);
    emitirMarcoRaices(builder, modulo, raices);

    llvm::BasicBlock* fin =
        llvm::BasicBlock::Create(*contexto_, "hilo_fin", fn);
    llvm::Value* anteriorRetorno = celdaRetorno_;
    celdaRetorno_ = nullptr;  // un hilo no puede retornar valores al creador
    finTrampolinHilo_ = fin;
    genBloque(f.cuerpo, builder, modulo, variables);
    finTrampolinHilo_ = nullptr;
    celdaRetorno_ = anteriorRetorno;
    if (!bloqueTerminado(builder)) builder.CreateBr(fin);
    builder.SetInsertPoint(fin);
    emitirRecogerNulo(builder, modulo);
    emitirSacarRaices(builder, modulo);
    llvm::Function* fnLiberar = abi_->declarar(modulo, "lat_hilo_liberar_recursos");
    builder.CreateCall(fnLiberar, {});
    builder.CreateRet(llvm::ConstantPointerNull::get(tipoPuntero));
}

void GeneradorLLVM::genHilo(HiloDef& h, llvm::IRBuilder<>& builder, llvm::Module& modulo,
                            const std::unordered_map<std::string, llvm::Value*>& variables) {
    if (!h.cuerpo) return;
    llvm::Function* trampolin = declararTrampolinHilo(*h.cuerpo, modulo);
    if (!trampolin) return;
    llvm::StructType* tipoLatValor = abi_->tipoLatValor();
    llvm::PointerType* tipoPuntero = llvm::PointerType::get(*contexto_, 0);

    size_t n = h.cuerpo->parametros.size();
    llvm::Value* arr = builder.CreateAlloca(tipoLatValor, builder.getInt64(n ? n : 1), "hilo_args");
    // Publicar las celdas como raices temporales mientras se evalúan las
    // capturas (mismo motivo que en GeneradorC::genHilo).
    for (size_t i = 0; i < n; ++i) {
        llvm::Value* slot = builder.CreateGEP(tipoLatValor, arr, builder.getInt64(i), "arg_slot");
        emitirTemporal(builder, modulo, slot);
    }
    for (size_t i = 0; i < n; ++i) {
        if (!h.cuerpo->parametros[i].valorInicial) continue;
        llvm::Value* valor = genExpr(*h.cuerpo->parametros[i].valorInicial, builder, modulo, variables);
        llvm::Value* slot = builder.CreateGEP(tipoLatValor, arr, builder.getInt64(i), "arg_slot");
        builder.CreateStore(builder.CreateLoad(tipoLatValor, valor), slot);
    }
    // struct LatHiloArgs { fn, nargs, args } -- se construye en memoria con
    // GEPs, nunca como struct por registro (misma regla que LatValor).
    llvm::StructType* tipoArgsHilo = llvm::StructType::get(
        *contexto_, {tipoPuntero, llvm::Type::getInt64Ty(*contexto_), tipoPuntero});
    llvm::Value* argsHilo = builder.CreateAlloca(tipoArgsHilo, nullptr, "hilo_args_struct");
    builder.CreateStore(trampolin,
        builder.CreateGEP(tipoArgsHilo, argsHilo, {builder.getInt32(0), builder.getInt32(0)}, "campo_fn"));
    builder.CreateStore(builder.getInt64(n),
        builder.CreateGEP(tipoArgsHilo, argsHilo, {builder.getInt32(0), builder.getInt32(1)}, "campo_nargs"));
    builder.CreateStore(arr,
        builder.CreateGEP(tipoArgsHilo, argsHilo, {builder.getInt32(0), builder.getInt32(2)}, "campo_args"));

    llvm::Function* fnCrear = abi_->declarar(modulo, "lat_hilo_crear");
    llvm::Value* celdaManejar = variables.at(h.nombre);
    builder.CreateCall(fnCrear, {celdaManejar, trampolin, argsHilo});
    llvm::Function* fnIniciar = abi_->declarar(modulo, "lat_hilo_iniciar");
    builder.CreateCall(fnIniciar, {celdaManejar});
    for (size_t i = 0; i < n; ++i) emitirSacarTemporal(builder, modulo);
}

llvm::Function* GeneradorLLVM::obtenerWrapperFuncion(const std::string& nombre,
                                                     const InfoFuncionUsuario& info,
                                                     llvm::Module& modulo) {
    auto it = wrappersFuncion_.find(nombre);
    if (it != wrappersFuncion_.end()) return it->second;

    llvm::PointerType* tipoPuntero = llvm::PointerType::get(*contexto_, 0);
    // Firma del wrapper: void wrapper(ptr sret %ret, i32 %nargs, ptr %args)
    // -- compatible con LatFnLLVM, la firma que esperan
    // lat_llamar_funcion_llvm_args / lat_obj_llamar_metodo_llvm_args.
    std::vector<llvm::Type*> tiposWrapper{tipoPuntero, llvm::Type::getInt32Ty(*contexto_), tipoPuntero};
    llvm::FunctionType* tipoFnWrapper =
        llvm::FunctionType::get(llvm::Type::getVoidTy(*contexto_), tiposWrapper, /*isVarArg=*/false);

    llvm::Function* wrapper = llvm::Function::Create(
        tipoFnWrapper, llvm::Function::InternalLinkage,
        prefijoSimbolos_ + "lat_fn_wrapper_" + nombre, &modulo);
    wrapper->addParamAttr(0, llvm::Attribute::getWithStructRetType(*contexto_, abi_->tipoLatValor()));

    // Construir el cuerpo del wrapper con un IRBuilder independiente
    // (no usamos el builder de genExpr, que está posicionado en otro bloque).
    llvm::IRBuilder<> builderWrapper(*contexto_);
    llvm::BasicBlock* entrada = llvm::BasicBlock::Create(*contexto_, "entrada", wrapper);
    builderWrapper.SetInsertPoint(entrada);

    auto argumento = wrapper->arg_begin();
    llvm::Value* celdaRetorno = &*argumento++;  // %ret  (sret)
    llvm::Value* nargs = &*argumento++;         // %nargs
    llvm::Value* args = &*argumento;            // %args (array de LatValor)

    llvm::StructType* tipoLatValor = abi_->tipoLatValor();

    std::vector<llvm::Value*> raices;
    for (auto& [nombre, celda] : globales_) raices.push_back(celda);
    emitirMarcoRaices(builderWrapper, modulo, raices);

    // Preparar argumentos para la llamada a la función de usuario real.
    std::vector<llvm::Value*> argsUsuario{celdaRetorno};

    if (info.variadico) {
        // Pasar nargs y el array completo como lat_resto (ptr %args).
        argsUsuario.push_back(nargs);
        argsUsuario.push_back(args);
    } else {
        // Pasar cada parámetro fijo como puntero a celda (ptr), no como struct
        // por valor. La función de usuario espera (ptr sret, ptr param0, ...).
        // La celda se llena con el argumento recibido o con `nulo`; los
        // valores por defecto se aplican aquí también para que una llamada
        // a través de un valor función (wrapper) sea equivalente a la llamada
        // directa por nombre, que completa los defaults en el callsite.
        for (size_t i = 0; i < info.numParametros; i++) {
            llvm::Value* celda = genArgumentoDeArray(
                args, nargs, i, builderWrapper, modulo,
                "wrapper_arg_" + std::to_string(i));
            if (i < info.valoresDefecto.size() && info.valoresDefecto[i]) {
                llvm::Function* fnWrapper = builderWrapper.GetInsertBlock()->getParent();
                llvm::BasicBlock* bloquePresente =
                    llvm::BasicBlock::Create(*contexto_, "wrapper_defecto_presente", fnWrapper);
                llvm::BasicBlock* bloqueAusente =
                    llvm::BasicBlock::Create(*contexto_, "wrapper_defecto_ausente", fnWrapper);
                llvm::BasicBlock* bloqueFin =
                    llvm::BasicBlock::Create(*contexto_, "wrapper_defecto_fin", fnWrapper);
                llvm::Value* hayArgumento =
                    builderWrapper.CreateICmpSGT(nargs, builderWrapper.getInt32((int)i),
                                                 "wrapper_hay_argumento");
                builderWrapper.CreateCondBr(hayArgumento, bloquePresente, bloqueAusente);

                builderWrapper.SetInsertPoint(bloqueAusente);
                llvm::Value* defecto =
                    genExpr(*info.valoresDefecto[i], builderWrapper, modulo, globales_);
                if (defecto)
                    builderWrapper.CreateStore(
                        builderWrapper.CreateLoad(tipoLatValor, defecto), celda);
                builderWrapper.CreateBr(bloqueFin);

                builderWrapper.SetInsertPoint(bloquePresente);
                builderWrapper.CreateBr(bloqueFin);
                builderWrapper.SetInsertPoint(bloqueFin);
            }
            argsUsuario.push_back(celda);
        }
    }

    builderWrapper.CreateCall(info.fn, argsUsuario);
    emitirRecoger(builderWrapper, modulo, celdaRetorno);
    emitirSacarRaices(builderWrapper, modulo);
    builderWrapper.CreateRetVoid();

    wrappersFuncion_[nombre] = wrapper;
    return wrapper;
}

void GeneradorLLVM::recolectarTipos(Programa& programa) {
    clases_.clear();
    estructuras_.clear();
    interfaces_.clear();
    for (auto& s : programa.sentencias) {
        if (auto* c = dynamic_cast<ClaseDef*>(s.get())) {
            clases_[c->nombre] = c;
        } else if (auto* e = dynamic_cast<EstructuraDef*>(s.get())) {
            estructuras_[e->nombre] = e;
        } else if (auto* i = dynamic_cast<InterfazDef*>(s.get()))
            interfaces_[i->nombre] = i;
        else if (auto* e = dynamic_cast<EnumDef*>(s.get()))
            enumeradores_[e->nombre] = e;
    }
}

// Hallazgo real (auditoría de input/): ver el comentario de esta función en
// compiler_llvm.h. Cada variable/constante de nivel superior pasa de ser un
// `alloca` local al entry block de `main` a un `llvm::GlobalVariable` real
// del módulo -- visible por nombre desde cualquier función/método, no solo
// desde `main`.
void GeneradorLLVM::declararGlobales(Programa& programa, llvm::Module& modulo,
                                     const std::set<std::string>* definidas) {
    globales_.clear();
    std::set<std::string> nombres;
    recolectarVariables(programa.sentencias, nombres, {});

    // "global" (ver compiler_llvm.h, globalesExplicitos_): mismo storage
    // (GlobalVariable, ya cubierto arriba) que cualquier otra variable de
    // nivel superior -- lo único que necesita esta palabra clave es que
    // genFuncion/genMetodo no vuelvan a declarar un alloca local con el
    // mismo nombre.
    globalesExplicitos_.clear();
    recolectarGlobalesExplicitos(programa.sentencias, globalesExplicitos_);

    llvm::StructType* tipoLatValor = abi_->tipoLatValor();
    for (const std::string& nombre : nombres) {
        llvm::GlobalValue::LinkageTypes enlace;
        llvm::Constant* inicializador;
        if (!definidas) {
            // Modo normal: definicion interna, como siempre.
            enlace = llvm::GlobalValue::InternalLinkage;
            inicializador = llvm::Constant::getNullValue(tipoLatValor);
        } else if (definidas->count(nombre)) {
            // (R3) Ya materializada por una celda anterior: declaracion
            // externa (sin inicializador), que el JIT resuelve contra el
            // modulo que la definio.
            enlace = llvm::GlobalValue::ExternalLinkage;
            inicializador = nullptr;
        } else {
            // (R3) Nueva variable de la sesion: definicion externa cero
            // inicializada (LAT_NULO == 0), visible para celdas posteriores.
            enlace = llvm::GlobalValue::ExternalLinkage;
            inicializador = llvm::Constant::getNullValue(tipoLatValor);
        }
        auto* gv = new llvm::GlobalVariable(modulo, tipoLatValor, /*isConstant=*/false, enlace,
                                            inicializador, "v_" + nombre);
        globales_[nombre] = gv;
    }
}

// PLAN_FFI.md (F6): registra cada firma de un bloque "externo" de nivel
// superior (mismo alcance que recolectarTipos: no desciende dentro de
// bloques anidados) y las bibliotecas nombradas por "enlazar" -- equivalente
// a GeneradorC::recolectarExterno (compiler.cpp).
void GeneradorLLVM::recolectarExterno(Programa& programa) {
    funcionesExternas_.clear();
    bibliotecasEnlazar_.clear();
    for (auto& s : programa.sentencias) {
        if (auto* ext = dynamic_cast<ExternoBloque*>(s.get())) {
            if (!ext->enlazar.empty()) bibliotecasEnlazar_.insert(ext->enlazar);
            for (const FuncionExterna& fe : ext->funciones) {
                InfoFuncionExterna info;
                info.tipoRetorno = fe.tipoRetorno;
                for (const ParamFFI& p : fe.parametros) info.parametrosTipo.push_back(p.tipo);
                funcionesExternas_[fe.nombre] = std::move(info);
            }
        }
    }
}

// PLAN_FFI.md (F6): declara (o recupera) el símbolo nativo con su firma C
// real -- nunca la firma empaquetada de una función de usuario/runtime.
llvm::Function* GeneradorLLVM::declararExterno(const std::string& nombre, const InfoFuncionExterna& info,
                                               llvm::Module& modulo) {
    if (llvm::Function* existente = modulo.getFunction(nombre)) return existente;
    llvm::Type* tipoRet = tipoLLVMdeFFI(info.tipoRetorno, *contexto_);
    std::vector<llvm::Type*> tipos;
    for (TipoFFI t : info.parametrosTipo) tipos.push_back(tipoLLVMdeFFI(t, *contexto_));
    llvm::FunctionType* tipoFn = llvm::FunctionType::get(tipoRet, tipos, /*isVarArg=*/false);
    return llvm::Function::Create(tipoFn, llvm::Function::ExternalLinkage, nombre, &modulo);
}

// PLAN_FFI.md (F6): extrae/convierte un argumento LatValor al valor C
// primitivo esperado por la firma FFI. 'arg' ya se evaluó como máximo una
// vez (genExpr se llama una sola vez acá) antes de cualquier bifurcación --
// a diferencia del backend C, que necesita un temporal explícito para el
// mismo propósito (ver GeneradorC::genArgumentoFFI), acá 'celdaArg' ya ES
// ese único valor, así que ninguna rama vuelve a evaluar la expresión.
llvm::Value* GeneradorLLVM::genArgumentoFFI(Expresion* arg, TipoFFI tipo, const std::string& nombreFn,
                                            int indice, llvm::IRBuilder<>& builder, llvm::Module& modulo,
                                            const std::unordered_map<std::string, llvm::Value*>& variables) {
    if (!arg) return nullptr;
    llvm::StructType* tipoLatValor = abi_->tipoLatValor();
    llvm::PointerType* tipoPuntero = llvm::PointerType::get(*contexto_, 0);
    llvm::Value* celdaArg = genExpr(*arg, builder, modulo, variables);
    if (!celdaArg) return nullptr;

    if (tipo == TipoFFI::Puntero) {
        // Hallazgo de F4 (ver PLAN_FFI.md): el literal "nulo" es un puntero
        // nulo válido, pero LAT_NULO != LAT_PUNTERO para
        // lat_ffi_verificar_tipo -- hay que desviarlo a un puntero NULL real
        // ANTES de la verificación dinámica (llamar a
        // lat_ffi_verificar_tipo sobre un LAT_NULO real terminaría el
        // proceso). Requiere una bifurcación real (basic blocks + PHI), no
        // un simple Select: el lado "verificar" no debe ejecutarse cuando
        // el valor es LAT_NULO.
        llvm::Function* fnActual = builder.GetInsertBlock()->getParent();
        llvm::Value* tipoCampoPtr = builder.CreateStructGEP(tipoLatValor, celdaArg, 0, "ffi_arg_tipo_ptr");
        llvm::Value* tipoVal = builder.CreateLoad(builder.getInt32Ty(), tipoCampoPtr, "ffi_arg_tipo");
        llvm::Value* esNulo = builder.CreateICmpEQ(tipoVal, builder.getInt32(LAT_NULO), "ffi_arg_es_nulo");

        llvm::BasicBlock* bloqueNulo = llvm::BasicBlock::Create(*contexto_, "ffi_ptr_nulo", fnActual);
        llvm::BasicBlock* bloqueVerificar =
            llvm::BasicBlock::Create(*contexto_, "ffi_ptr_verificar", fnActual);
        llvm::BasicBlock* bloqueFin = llvm::BasicBlock::Create(*contexto_, "ffi_ptr_fin", fnActual);
        builder.CreateCondBr(esNulo, bloqueNulo, bloqueVerificar);

        builder.SetInsertPoint(bloqueNulo);
        llvm::Value* nuloPtr = llvm::ConstantPointerNull::get(tipoPuntero);
        builder.CreateBr(bloqueFin);

        builder.SetInsertPoint(bloqueVerificar);
        llvm::Function* fnVerificar = abi_->declarar(modulo, "lat_ffi_verificar_tipo");
        llvm::Value* nombreC = builder.CreateGlobalStringPtr(nombreFn, "ffi_fn_nombre", 0, &modulo);
        llvm::Value* verificado = builder.CreateAlloca(tipoLatValor, nullptr, "ffi_arg_verificado");
        builder.CreateCall(fnVerificar, {verificado, celdaArg, builder.getInt32(LAT_PUNTERO), nombreC,
                                         builder.getInt32(indice)});
        llvm::Value* comoPtr = builder.CreateStructGEP(tipoLatValor, verificado, 1, "ffi_arg_como");
        llvm::Value* punteroVal = builder.CreateLoad(tipoPuntero, comoPtr, "ffi_arg_puntero");
        builder.CreateBr(bloqueFin);

        builder.SetInsertPoint(bloqueFin);
        llvm::PHINode* resultado = builder.CreatePHI(tipoPuntero, 2, "ffi_arg_puntero_final");
        resultado->addIncoming(nuloPtr, bloqueNulo);
        resultado->addIncoming(punteroVal, bloqueVerificar);
        return resultado;
    }

    // Resto de tipos FFI: chequeo dinámico siempre (defensa en profundidad,
    // igual que lat_verificar_tipo para un parámetro anotado de una función
    // normal -- ver GeneradorC::genArgumentoFFI), seguido de GEP+load sobre
    // el campo "como" real (ver Codegen del plan: extractvalue/GEP + load,
    // nunca ".como.X" -- eso es sintaxis de C).
    llvm::Function* fnVerificar = abi_->declarar(modulo, "lat_ffi_verificar_tipo");
    llvm::Value* nombreC = builder.CreateGlobalStringPtr(nombreFn, "ffi_fn_nombre", 0, &modulo);
    llvm::Value* verificado = builder.CreateAlloca(tipoLatValor, nullptr, "ffi_arg_verificado");
    builder.CreateCall(fnVerificar, {verificado, celdaArg, builder.getInt32(tipoFFIaLatTipo(tipo)),
                                     nombreC, builder.getInt32(indice)});
    llvm::Value* comoPtr = builder.CreateStructGEP(tipoLatValor, verificado, 1, "ffi_arg_como");

    switch (tipo) {
        case TipoFFI::Logico:
            return builder.CreateLoad(builder.getInt32Ty(), comoPtr, "ffi_arg_logico");
        case TipoFFI::Cadena:
            return builder.CreateLoad(tipoPuntero, comoPtr, "ffi_arg_cadena");
        case TipoFFI::Numero:
            return builder.CreateLoad(builder.getDoubleTy(), comoPtr, "ffi_arg_numero");
        case TipoFFI::Real32: {
            llvm::Value* numero = builder.CreateLoad(builder.getDoubleTy(), comoPtr, "ffi_arg_real");
            return builder.CreateFPTrunc(numero, builder.getFloatTy(), "ffi_arg_real32");
        }
        default: {
            // Entero8/16/32/64, Natural8/16/32/64: LAT_NUMERO comparte
            // storage double (ver tabla de tipos FFI del plan); el ancho C
            // exacto se aplica con fptosi/fptoui, equivalente al cast C
            // "(int32_t)v.como.numero" de GeneradorC::genArgumentoFFI.
            llvm::Value* numero = builder.CreateLoad(builder.getDoubleTy(), comoPtr, "ffi_arg_numero_raw");
            llvm::Type* tipoDestino = tipoLLVMdeFFI(tipo, *contexto_);
            return esTipoFFINatural(tipo)
                       ? builder.CreateFPToUI(numero, tipoDestino, "ffi_arg_entero")
                       : builder.CreateFPToSI(numero, tipoDestino, "ffi_arg_entero");
        }
    }
}

// PLAN_FFI.md (F6): llamada real al símbolo nativo (ya declarado por
// declararExterno) y empaquetado del resultado en una celda %LatValor --
// equivalente a GeneradorC::genLlamadaExterna.
llvm::Value* GeneradorLLVM::genLlamadaExterna(const std::string& nombre, const InfoFuncionExterna& info,
                                              Llamada& ll, llvm::IRBuilder<>& builder, llvm::Module& modulo,
                                              const std::unordered_map<std::string, llvm::Value*>& variables) {
    llvm::StructType* tipoLatValor = abi_->tipoLatValor();
    llvm::Function* fnExterna = declararExterno(nombre, info, modulo);

    std::vector<llvm::Value*> argsNativos;
    for (size_t i = 0; i < info.parametrosTipo.size(); i++) {
        Expresion* arg = (i < ll.argumentos.size()) ? ll.argumentos[i].get() : nullptr;
        llvm::Value* v = genArgumentoFFI(arg, info.parametrosTipo[i], nombre, static_cast<int>(i + 1),
                                         builder, modulo, variables);
        if (!v) return nullptr;
        argsNativos.push_back(v);
    }
    llvm::Value* llamadaNativa = builder.CreateCall(fnExterna, argsNativos);

    llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "ffi_ret_celda");
    switch (info.tipoRetorno) {
        case TipoFFI::Nulo: {
            llvm::Function* fnNulo = abi_->declarar(modulo, "lat_nulo");
            builder.CreateCall(fnNulo, {celda});
            break;
        }
        case TipoFFI::Logico: {
            llvm::Function* fnLogico = abi_->declarar(modulo, "lat_logico");
            builder.CreateCall(fnLogico, {celda, llamadaNativa});
            break;
        }
        case TipoFFI::Cadena: {
            llvm::Function* fnCadena = abi_->declarar(modulo, "lat_cadena");
            builder.CreateCall(fnCadena, {celda, llamadaNativa});
            break;
        }
        case TipoFFI::Puntero: {
            llvm::Function* fnPuntero = abi_->declarar(modulo, "lat_puntero");
            builder.CreateCall(fnPuntero, {celda, llamadaNativa});
            break;
        }
        default: {
            // Numero + Entero*/Natural*: empaquetar como double (lat_numero)
            // -- mismo riesgo de precisión en enteros de 64 bits documentado
            // en PLAN_FFI.md, igual que GeneradorC::genLlamadaExterna.
            llvm::Function* fnNumero = abi_->declarar(modulo, "lat_numero");
            llvm::Value* comoDouble = llamadaNativa;
            if (info.tipoRetorno == TipoFFI::Real32) {
                comoDouble = builder.CreateFPExt(llamadaNativa, builder.getDoubleTy(),
                                                  "ffi_ret_real32");
            } else if (info.tipoRetorno != TipoFFI::Numero) {
                comoDouble = esTipoFFINatural(info.tipoRetorno)
                                 ? builder.CreateUIToFP(llamadaNativa, builder.getDoubleTy())
                                 : builder.CreateSIToFP(llamadaNativa, builder.getDoubleTy());
            }
            builder.CreateCall(fnNumero, {celda, comoDouble});
            break;
        }
    }
    return celda;
}

llvm::Function* GeneradorLLVM::declararMetodo(const std::string& claseNombre, MetodoDef& metodo,
                                              llvm::Module& modulo, bool externa) {
    std::string nombreFn = "lat_fn_" + claseNombre + "_" + metodo.nombre;
    if (llvm::Function* existente = modulo.getFunction(nombreFn)) return existente;

    llvm::PointerType* tipoPuntero = llvm::PointerType::get(*contexto_, /*AddressSpace=*/0);
    llvm::Type* tipoI32 = llvm::Type::getInt32Ty(*contexto_);
    // sret, nargs, args -- ver el comentario de esta función en
    // compiler_llvm.h para por qué la firma es "empaquetada" (nargs +
    // array) en vez del puntero-por-parámetro que usa declararFuncion.
    std::vector<llvm::Type*> tipos{tipoPuntero, tipoI32, tipoPuntero};
    llvm::FunctionType* tipoFn =
        llvm::FunctionType::get(llvm::Type::getVoidTy(*contexto_), tipos, /*isVarArg=*/false);

    // (R3) En modo REPL todo es externo: una definicion nueva debe quedar
    // visible para celdas posteriores y una ya materializada se declara sin
    // cuerpo.
    llvm::GlobalValue::LinkageTypes enlace =
        (modoRepl_ || externa) ? llvm::GlobalValue::ExternalLinkage
                               : llvm::GlobalValue::InternalLinkage;
    llvm::Function* fn = llvm::Function::Create(tipoFn, enlace, nombreFn, &modulo);
    fn->addParamAttr(0, llvm::Attribute::getWithStructRetType(*contexto_, abi_->tipoLatValor()));
    return fn;
}

llvm::Value* GeneradorLLVM::genArgumentoDeArray(llvm::Value* argsPtr, llvm::Value* nargs, size_t idx,
                                                llvm::IRBuilder<>& builder, llvm::Module& modulo,
                                                const std::string& nombreCelda) {
    llvm::StructType* tipoLatValor = abi_->tipoLatValor();
    llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, nombreCelda);

    llvm::Function* fnActual = builder.GetInsertBlock()->getParent();
    llvm::BasicBlock* bloquePresente = llvm::BasicBlock::Create(*contexto_, "arg_presente", fnActual);
    llvm::BasicBlock* bloqueAusente = llvm::BasicBlock::Create(*contexto_, "arg_ausente", fnActual);
    llvm::BasicBlock* bloqueFin = llvm::BasicBlock::Create(*contexto_, "arg_fin", fnActual);

    llvm::Value* cond = builder.CreateICmpSGT(nargs, builder.getInt32((int)idx), "hay_arg");
    builder.CreateCondBr(cond, bloquePresente, bloqueAusente);

    builder.SetInsertPoint(bloquePresente);
    llvm::Value* slot = builder.CreateGEP(tipoLatValor, argsPtr, builder.getInt64(idx), "arg_slot");
    builder.CreateStore(builder.CreateLoad(tipoLatValor, slot), celda);
    builder.CreateBr(bloqueFin);

    builder.SetInsertPoint(bloqueAusente);
    llvm::Function* fnNulo = abi_->declarar(modulo, "lat_nulo");
    builder.CreateCall(fnNulo, {celda});
    builder.CreateBr(bloqueFin);

    builder.SetInsertPoint(bloqueFin);
    return celda;
}

void GeneradorLLVM::genMetodo(const std::string& claseNombre, MetodoDef& metodo,
                              const std::string& padreNombre, llvm::Module& modulo) {
    if (metodo.esAbstracto) return;

    // (R3) Un metodo ya materializado en un modulo anterior se declara
    // externo solo si se referencia (declararMetodo); aqui no se vuelve a
    // generar su cuerpo.
    if (modoRepl_ && metodosDefinidosRepl_ &&
        metodosDefinidosRepl_->count(claseNombre + "." + metodo.nombre))
        return;

    llvm::Function* fn = declararMetodo(claseNombre, metodo, modulo);
    etiquetasBloques_.clear();
    funcionEtiquetas_ = fn;
    if (!fn->empty()) return;  // ya se generó el cuerpo (llamada repetida).

    llvm::StructType* tipoLatValor = abi_->tipoLatValor();
    llvm::IRBuilder<> builder(*contexto_);
    llvm::BasicBlock* entrada = llvm::BasicBlock::Create(*contexto_, "entrada", fn);
    builder.SetInsertPoint(entrada);

    auto argumento = fn->arg_begin();
    llvm::Value* celdaRetorno = &*argumento++;
    llvm::Value* nargs = &*argumento++;
    llvm::Value* argsPtr = &*argumento++;

    // Arranca con una copia de globales_ -- mismo motivo/mismo hallazgo real
    // que en genFuncion (ver su comentario y el de compiler_llvm.h).
    std::unordered_map<std::string, llvm::Value*> variables = globales_;
    bool instancia = !metodo.esEstatico;
    if (instancia)
        variables["este"] = genArgumentoDeArray(argsPtr, nargs, 0, builder, modulo, "este");

    size_t offset = instancia ? 1 : 0;
    for (size_t i = 0; i < metodo.parametros.size(); i++) {
        variables[metodo.parametros[i].nombre] =
            genArgumentoDeArray(argsPtr, nargs, i + offset, builder, modulo, "v_" + metodo.parametros[i].nombre);
    }

    std::set<std::string> excluir;
    if (instancia) excluir.insert("este");
    for (const auto& p : metodo.parametros) excluir.insert(p.nombre);
    excluir.insert(globalesExplicitos_.begin(), globalesExplicitos_.end());

    std::set<std::string> nombresLocales;
    recolectarVariables(metodo.cuerpo, nombresLocales, excluir);
    auto locales = declararLocales(nombresLocales, builder, modulo);
    for (auto& [nombre, celda] : locales) variables[nombre] = celda;  // sobrescribe, ver genFuncion

    std::vector<llvm::Value*> raices;
    for (auto& [nombre, celda] : globales_) raices.push_back(celda);
    for (auto& [nombre, celda] : variables) raices.push_back(celda);  // incluye "este"
    emitirMarcoRaices(builder, modulo, raices);

    // Completar los argumentos omitidos dentro del método (nargs/args), con
    // el marco de raíces ya activo. Así el despacho dinámico usa siempre los
    // valores por defecto de la clase concreta, no los de un método con el
    // mismo nombre en otra clase.
    llvm::Function* fnActual = builder.GetInsertBlock()->getParent();
    for (size_t i = 0; i < metodo.parametros.size(); ++i) {
        const ParamFuncion& p = metodo.parametros[i];
        if (!p.valorDefecto) continue;
        llvm::Value* celda = variables[p.nombre];
        llvm::BasicBlock* bloquePresente =
            llvm::BasicBlock::Create(*contexto_, "defecto_presente", fnActual);
        llvm::BasicBlock* bloqueAusente =
            llvm::BasicBlock::Create(*contexto_, "defecto_ausente", fnActual);
        llvm::BasicBlock* bloqueFin =
            llvm::BasicBlock::Create(*contexto_, "defecto_fin", fnActual);
        llvm::Value* cond = builder.CreateICmpSGT(nargs, builder.getInt32((int)(i + offset)),
                                                  "hay_argumento");
        builder.CreateCondBr(cond, bloquePresente, bloqueAusente);

        builder.SetInsertPoint(bloqueAusente);
        llvm::Value* defecto = genExpr(*p.valorDefecto, builder, modulo, variables);
        if (!defecto) return;
        builder.CreateStore(builder.CreateLoad(tipoLatValor, defecto), celda);
        builder.CreateBr(bloqueFin);

        builder.SetInsertPoint(bloquePresente);
        builder.CreateBr(bloqueFin);
        builder.SetInsertPoint(bloqueFin);
    }

    // Chequeos de tipo de parámetros anotados -- paridad con
    // GeneradorC::genMetodo/genFuncion. PLAN_GENERICOS.md: erasure -- ver
    // comentario equivalente en GeneradorLLVM::genFuncion.
    std::set<std::string> genericosMetodo;
    for (const auto& g : metodo.genericos) genericosMetodo.insert(g.nombre);
    if (auto itClase = clases_.find(claseNombre); itClase != clases_.end())
        for (const auto& g : itClase->second->genericos) genericosMetodo.insert(g.nombre);
    if (auto itEstructura = estructuras_.find(claseNombre); itEstructura != estructuras_.end())
        for (const auto& g : itEstructura->second->genericos) genericosMetodo.insert(g.nombre);
    for (const auto& p : metodo.parametros) {
        if (p.tipo == TipoAnotado::Ninguno) continue;
        if (p.tipo == TipoAnotado::Objeto && genericosMetodo.count(p.tipoClase)) continue;
        llvm::Function* fnVerificar = abi_->declarar(modulo, "lat_verificar_tipo");
        llvm::Value* celdaParam = variables[p.nombre];
        llvm::Value* nombreC = builder.CreateGlobalStringPtr(p.nombre, "nombre_param", 0, &modulo);
        llvm::Value* verificado = builder.CreateAlloca(tipoLatValor, nullptr, "param_verificado");
        builder.CreateCall(fnVerificar, {verificado, celdaParam,
                                         builder.getInt32(tipoAnotadoALatTipo(p.tipo)), nombreC,
                                         builder.getInt32(metodo.linea)});
        builder.CreateStore(builder.CreateLoad(tipoLatValor, verificado), celdaParam);
    }

    std::string anteriorClase = actualClase_;
    std::string anteriorPadre = actualPadre_;
    actualClase_ = claseNombre;
    actualPadre_ = padreNombre;

    llvm::Value* anteriorRetorno = celdaRetorno_;
    celdaRetorno_ = celdaRetorno;
    genBloque(metodo.cuerpo, builder, modulo, variables);
    if (!bloqueTerminado(builder)) {
        llvm::Function* fnNulo = abi_->declarar(modulo, "lat_nulo");
        builder.CreateCall(fnNulo, {celdaRetorno});
        emitirRecoger(builder, modulo, celdaRetorno);
        emitirSacarRaices(builder, modulo);
        builder.CreateRetVoid();
    }
    celdaRetorno_ = anteriorRetorno;

    actualClase_ = anteriorClase;
    actualPadre_ = anteriorPadre;
}

void GeneradorLLVM::genClase(ClaseDef& c, llvm::Module& modulo) {
    std::string anteriorClase = actualClase_;
    std::string anteriorPadre = actualPadre_;
    actualClase_ = c.nombre;
    actualPadre_ = c.padre;
    for (MetodoDef& metodo : c.metodos)
        genMetodo(c.nombre, metodo, c.padre, modulo);
    actualClase_ = anteriorClase;
    actualPadre_ = anteriorPadre;
}

void GeneradorLLVM::genEstructura(EstructuraDef& e, llvm::Module& modulo) {
    std::string anteriorClase = actualClase_;
    std::string anteriorPadre = actualPadre_;
    actualClase_ = e.nombre;
    actualPadre_.clear();
    for (MetodoDef& metodo : e.metodos)
        genMetodo(e.nombre, metodo, "", modulo);
    actualClase_ = anteriorClase;
    actualPadre_ = anteriorPadre;
}

void GeneradorLLVM::genInterfaz(InterfazDef& /*i*/) {
    // Una interfaz no tiene ningún cuerpo que traducir -- paridad exacta con
    // GeneradorC::genInterfaz.
}

std::unique_ptr<llvm::Module> GeneradorLLVM::generar(Programa& programa) {
    auto modulo = std::make_unique<llvm::Module>("latino_modulo", *contexto_);

    FuncionDef* funcionPrincipal = nullptr;
    FuncionDef* funcionInicio = nullptr;
    for (auto& sentencia : programa.sentencias) {
        if (auto* funcion = dynamic_cast<FuncionDef*>(sentencia.get())) {
            if (funcion->nombre == "principal") funcionPrincipal = funcion;
            else if (funcion->nombre == "inicio") funcionInicio = funcion;
        }
    }
    if (!funcionPrincipal) funcionPrincipal = funcionInicio;

    recolectarTipos(programa);
    recolectarExterno(programa);  // PLAN_FFI.md (F6)
    declararGlobales(programa, *modulo);  // hallazgo real, ver compiler_llvm.h
    recolectarAnonimas(programa);

    // Prototipos de las funciones de usuario primero -- permite recursión
    // indirecta (mutua) exactamente igual que el patrón de dos pasadas de
    // GeneradorC::generarCuerpo: si se generara el cuerpo de cada función
    // inmediatamente, una función que llama a otra declarada más adelante en
    // el programa no encontraría todavía su prototipo.
    std::vector<FuncionDef*> funcionesUsuario;
    for (auto& s : programa.sentencias)
        if (auto* f = dynamic_cast<FuncionDef*>(s.get()))
            funcionesUsuario.push_back(f);
    for (FuncionDef* f : funcionesUsuario)
        declararFuncion(*f, *modulo);
    for (FuncionAnonima* f : anonimas_) {
        declararFuncionAnonima(*f, *modulo);
        if (cuerposHilo_.count(f)) declararTrampolinHilo(*f, *modulo);
    }
    for (FuncionDef* f : funcionesUsuario)
        genFuncion(*f, *modulo);
    for (FuncionAnonima* f : anonimas_) {
        genFuncionAnonima(*f, *modulo);
        if (cuerposHilo_.count(f)) genTrampolinHilo(*f, *modulo);
    }

    for (auto& [nombre, c] : clases_)
        genClase(*c, *modulo);
    for (auto& [nombre, e] : estructuras_)
        genEstructura(*e, *modulo);
    for (auto& [nombre, i] : interfaces_)
        genInterfaz(*i);

    // main(int argc, char** argv) -- equivalente al "int main(int argc,
    // char *argv[])" que emite GeneradorC::generarCuerpo.
    llvm::IRBuilder<> builder(*contexto_);
    llvm::PointerType* tipoPuntero = llvm::PointerType::get(*contexto_, /*AddressSpace=*/0);
    llvm::FunctionType* tipoMain = llvm::FunctionType::get(
        builder.getInt32Ty(), {builder.getInt32Ty(), tipoPuntero}, /*isVarArg=*/false);
    llvm::Function* main = llvm::Function::Create(
        tipoMain, llvm::Function::ExternalLinkage, "main", modulo.get());
    llvm::Value* argc = main->getArg(0);
    llvm::Value* argv = main->getArg(1);
    argc->setName("argc");
    argv->setName("argv");

    llvm::BasicBlock* entrada = llvm::BasicBlock::Create(*contexto_, "entrada", main);
    etiquetasBloques_.clear();
    funcionEtiquetas_ = main;
    builder.SetInsertPoint(entrada);

    // lat_set_args(argc, argv) -- paridad con GeneradorC::generarCuerpo.
    llvm::Function* fnSetArgs = abi_->declarar(*modulo, "lat_set_args");
    builder.CreateCall(fnSetArgs, {argc, argv});

    // Registrar los miembros de cada enumerador antes de cualquier sentencia,
    // para que `enum.valores(Tipo)` y `Tipo.Miembro` resuelvan desde el inicio.
    {
        llvm::StructType* tipoLatValor = abi_->tipoLatValor();
        llvm::Function* fnAgregar = abi_->declarar(*modulo, "lat_enum_agregar_miembro");
        for (auto& [nombre, e] : enumeradores_) {
            for (auto& m : e->miembros) {
                llvm::Value* celda = builder.CreateAlloca(tipoLatValor, nullptr, "enum_agregar_ret");
                llvm::Value* strTipo = builder.CreateGlobalStringPtr(nombre, "enum_agregar_tipo",
                                                                     /*AddressSpace=*/0, modulo.get());
                llvm::Value* strMiembro = builder.CreateGlobalStringPtr(m.nombre,
                                                                        "enum_agregar_miembro",
                                                                        /*AddressSpace=*/0, modulo.get());
                llvm::Value* valD = llvm::ConstantFP::get(builder.getDoubleTy(), (double)m.valor);
                builder.CreateCall(fnAgregar, {celda, strTipo, strMiembro, valD});
            }
        }
    }

    // lat_abi_verificar(tam, alineacion, offset_tipo) -- Decisión 2 del
    // plan: confirma en runtime que el layout de LatValor que Clang derivó
    // en runtime_abi.ll (el que este generador asumió durante toda la
    // traducción) coincide con el que usó el compilador de C que construyó
    // latino.c -- pueden ser toolchains distintos. Los tres valores se leen
    // del mismo DataLayout que ya usa test_codegen_llvm.cpp para esta
    // comprobación (abi_->moduloOrigen(), nunca el del módulo destino, que
    // todavía no tiene DataLayout hasta que invocador_llvm.cpp lo fija).
    llvm::StructType* tipoLatValor = abi_->tipoLatValor();
    const llvm::DataLayout& dl = abi_->moduloOrigen().getDataLayout();
    const llvm::StructLayout* layout = dl.getStructLayout(tipoLatValor);
    llvm::Function* fnAbiVerificar = abi_->declarar(*modulo, "lat_abi_verificar");
    builder.CreateCall(fnAbiVerificar,
                       {llvm::ConstantInt::get(fnAbiVerificar->getArg(0)->getType(),
                                                layout->getSizeInBytes()),
                        llvm::ConstantInt::get(fnAbiVerificar->getArg(1)->getType(),
                                                dl.getABITypeAlign(tipoLatValor).value()),
                        llvm::ConstantInt::get(fnAbiVerificar->getArg(2)->getType(),
                                                layout->getElementOffset(0))});

    // Variables de nivel superior + el resto de las sentencias (genBloque/
    // genSentencia ya no traducen Incluir/FuncionDef/ClaseDef/EstructuraDef/
    // InterfazDef -- ver el comentario al final de genSentencia -- así que
    // no hace falta filtrarlas aquí, a diferencia de
    // GeneradorC::generarCuerpo, que sí filtra FuncionDef a mano). Ya no son
    // 'alloca' locales al entry block de este 'main': son las celdas
    // globales reales de declararGlobales() (mismas que ve cualquier
    // función/método), simplemente copiadas al 'variables' de este bloque.
    std::unordered_map<std::string, llvm::Value*> variables = globales_;

    std::vector<llvm::Value*> raicesMain;
    for (auto& [nombre, celda] : globales_) raicesMain.push_back(celda);
    emitirMarcoRaices(builder, *modulo, raicesMain);

    genBloque(programa.sentencias, builder, *modulo, variables);
    if (!bloqueTerminado(builder) && funcionPrincipal) {
        auto itFuncion = funciones_.find(funcionPrincipal->nombre);
        if (itFuncion != funciones_.end()) {
            std::vector<llvm::Value*> argumentos;
            if (funcionPrincipal->parametros.size() == 2) {
                llvm::StructType* tipoLatValor = abi_->tipoLatValor();

                llvm::Function* fnNumero = abi_->declarar(*modulo, "lat_numero");
                llvm::Value* argcLatino =
                    builder.CreateAlloca(tipoLatValor, nullptr, "principal_argc");
                llvm::Value* argcUsuario =
                    builder.CreateSub(argc, builder.getInt32(1), "argc_usuario");
                builder.CreateCall(fnNumero, {argcLatino,
                                              builder.CreateSIToFP(argcUsuario,
                                                                   builder.getDoubleTy())});
                argumentos.push_back(argcLatino);

                llvm::Function* fnArgs = abi_->declarar(*modulo, "lat_sis_args");
                llvm::Value* argvLatino =
                    builder.CreateAlloca(tipoLatValor, nullptr, "principal_argv");
                builder.CreateCall(fnArgs, {argvLatino});
                argumentos.push_back(argvLatino);
            }

            llvm::Value* retorno =
                builder.CreateAlloca(abi_->tipoLatValor(), nullptr, "principal_ret");
            argumentos.insert(argumentos.begin(), retorno);
            builder.CreateCall(itFuncion->second.fn, argumentos);
        }
    }
    if (!bloqueTerminado(builder)) {
        emitirRecogerNulo(builder, *modulo);
        emitirSacarRaices(builder, *modulo);
        builder.CreateRet(builder.getInt32(0));
    }
    // Si el programa terminó con un retornar en main (no debería: retornar
    // solo es válido dentro de función), genSentencia ya cerró el marco.

    if (llvm::verifyModule(*modulo, &llvm::errs())) {
        // Indica un bug del propio generador -- los errores de sintaxis/
        // semántica del programa de usuario ya se descartaron antes de
        // llegar aquí.
        return nullptr;
    }

    return modulo;
}

std::unique_ptr<llvm::Module> GeneradorLLVM::generarCelda(
    Programa& acumulado, const OpcionesGeneracionRepl& opciones) {
    // PLAN_REPL.md (R3): modo incremental. A partir de aqui el linkage de
    // funciones/metodos/globales es externo y los simbolos internos de la
    // celda llevan el prefijo de la sesion.
    modoRepl_ = true;
    prefijoSimbolos_ = opciones.prefijoSimbolos;

    // Estado por módulo: si el mismo GeneradorLLVM genera varias celdas, las
    // tablas nombre -> llvm::Function* de la celda anterior apuntarían a
    // funciones de otro llvm::Module. Se vacían aquí (SesionRepl usa un
    // generador por celda, pero generarCelda no debe depender de eso).
    funciones_.clear();
    wrappersFuncion_.clear();

    auto modulo = std::make_unique<llvm::Module>("latino_repl_celda", *contexto_);
    llvm::StructType* tipoLatValor = abi_->tipoLatValor();

    recolectarTipos(acumulado);
    recolectarExterno(acumulado);

    // El conjunto de variables se calcula sobre el AST acumulado completo (el
    // preludio `ans` y las globales de celdas viejas incluidas): las que la
    // sesion ya materializo se declaran externas; las nuevas se definen aqui.
    declararGlobales(acumulado, *modulo, &opciones.variablesDefinidas);

    // __repl_resultado no forma parte del AST del usuario: se agrega
    // explicitamente a globales_ para que sea alcanzable desde la celda y por
    // las raices del GC (D4). La primera celda la define; el resto la declara.
    llvm::GlobalVariable* resultado =
        modulo->getGlobalVariable(opciones.nombreGlobalResultado);
    if (!resultado) {
        resultado = new llvm::GlobalVariable(
            *modulo, tipoLatValor, /*isConstant=*/false,
            llvm::GlobalValue::ExternalLinkage,
            opciones.primeraCelda ? llvm::Constant::getNullValue(tipoLatValor)
                                  : nullptr,
            opciones.nombreGlobalResultado);
    }
    globales_[opciones.nombreGlobalResultado] = resultado;
    globalResultado_ = resultado;
    auto itAns = globales_.find(opciones.nombreGlobalAns);
    globalAns_ = (itAns != globales_.end()) ? itAns->second : nullptr;

    // Reset goto state for this cell main function.
    etiquetasBloques_.clear();
    funcionEtiquetas_ = nullptr;

    // (R3) Funciones anonimas: solo las de la celda nueva (las viejas viven en
    // sus modulos ya materializados) y con el prefijo de la celda para no
    // repetir `lat_fn_anon_0` en el JITDylib compartido. No se usa
    // recolectarAnonimas(acumulado): re-recolectaria el programa entero.
    anonimas_.clear();
    indicesAnonimas_.clear();
    funcionesAnonimas_.clear();
    trampolinesHilo_.clear();
    cuerposHilo_.clear();
    for (size_t i = opciones.inicioSentenciasCelda; i < acumulado.sentencias.size(); ++i)
        recolectarAnonimasEnSentencia(acumulado.sentencias[i].get());

    std::vector<FuncionDef*> funcionesUsuario;
    for (auto& sentencia : acumulado.sentencias) {
        if (auto* funcion = dynamic_cast<FuncionDef*>(sentencia.get()))
            funcionesUsuario.push_back(funcion);
    }

    // Prototipos de TODAS las funciones de usuario del AST acumulado: las
    // viejas quedan como declaraciones externas (el JIT las resuelve contra
    // su modulo); las nuevas se definen mas abajo.
    for (FuncionDef* funcion : funcionesUsuario) {
        bool externa = opciones.funcionesDefinidas.count(funcion->nombre) > 0;
        declararFuncion(*funcion, *modulo, externa);
    }
    for (FuncionAnonima* funcion : anonimas_)
        declararFuncionAnonima(*funcion, *modulo);
    for (FuncionAnonima* funcion : anonimas_)
        if (cuerposHilo_.count(funcion)) declararTrampolinHilo(*funcion, *modulo);

    for (FuncionDef* funcion : funcionesUsuario)
        if (!opciones.funcionesDefinidas.count(funcion->nombre))
            genFuncion(*funcion, *modulo);
    for (FuncionAnonima* funcion : anonimas_) {
        genFuncionAnonima(*funcion, *modulo);
        if (cuerposHilo_.count(funcion)) genTrampolinHilo(*funcion, *modulo);
    }

    // Tipos: los ya materializados no vuelven a generar sus metodos (sus
    // prototipos externos se crean bajo demanda en genExpr); los nuevos se
    // generan completos. genMetodo ademas salta cualquier metodo ya definido
    // (R3), por si los conjuntos de tipos y metodos no fueran consistentes.
    metodosDefinidosRepl_ = &opciones.metodosDefinidos;
    for (auto& [nombre, clase] : clases_) {
        if (opciones.tiposDefinidos.count(nombre)) continue;
        genClase(*clase, *modulo);
    }
    for (auto& [nombre, estructura] : estructuras_) {
        if (opciones.tiposDefinidos.count(nombre)) continue;
        genEstructura(*estructura, *modulo);
    }
    for (auto& [nombre, interfaz] : interfaces_)
        genInterfaz(*interfaz);
    metodosDefinidosRepl_ = nullptr;

    llvm::IRBuilder<> builder(*contexto_);
    llvm::FunctionType* tipoCelda =
        llvm::FunctionType::get(builder.getVoidTy(), {}, /*isVarArg=*/false);
    llvm::Function* celda = llvm::Function::Create(
        tipoCelda, llvm::GlobalValue::ExternalLinkage,
        opciones.nombreFuncionCelda, modulo.get());
    llvm::BasicBlock* entrada =
        llvm::BasicBlock::Create(*contexto_, "entrada", celda);
    builder.SetInsertPoint(entrada);
    etiquetasBloques_.clear();
    funcionEtiquetas_ = celda;

    // La primera celda inicializa el entorno del runtime una sola vez:
    // argumentos vacios + verificacion del ABI (mismo calculo que generar()).
    if (opciones.primeraCelda) {
        llvm::Function* fnSetArgs = abi_->declarar(*modulo, "lat_set_args");
        builder.CreateCall(fnSetArgs,
                           {llvm::ConstantInt::get(fnSetArgs->getArg(0)->getType(), 0),
                            llvm::ConstantPointerNull::get(
                                llvm::cast<llvm::PointerType>(fnSetArgs->getArg(1)->getType()))});

        const llvm::DataLayout& dl = abi_->moduloOrigen().getDataLayout();
        const llvm::StructLayout* layout = dl.getStructLayout(tipoLatValor);
        llvm::Function* fnAbiVerificar = abi_->declarar(*modulo, "lat_abi_verificar");
        builder.CreateCall(
            fnAbiVerificar,
            {llvm::ConstantInt::get(fnAbiVerificar->getArg(0)->getType(),
                                    layout->getSizeInBytes()),
             llvm::ConstantInt::get(fnAbiVerificar->getArg(1)->getType(),
                                    dl.getABITypeAlign(tipoLatValor).value()),
             llvm::ConstantInt::get(fnAbiVerificar->getArg(2)->getType(),
                                    layout->getElementOffset(0))});
    }

    // Miembros de los enums nuevos (los viejos ya quedaron registrados por el
    // modulo que los introdujo; lat_liberar_todo limpia el registro al
    // reiniciar la sesion).
    {
        llvm::Function* fnAgregar = abi_->declarar(*modulo, "lat_enum_agregar_miembro");
        for (auto& [nombre, e] : enumeradores_) {
            if (opciones.enumsDefinidos.count(nombre) ||
                opciones.tiposDefinidos.count(nombre))
                continue;
            for (auto& miembro : e->miembros) {
                llvm::Value* celdaEnum =
                    builder.CreateAlloca(tipoLatValor, nullptr, "enum_agregar_ret");
                llvm::Value* strTipo = builder.CreateGlobalStringPtr(
                    nombre, "enum_agregar_tipo", /*AddressSpace=*/0, modulo.get());
                llvm::Value* strMiembro = builder.CreateGlobalStringPtr(
                    miembro.nombre, "enum_agregar_miembro", /*AddressSpace=*/0,
                    modulo.get());
                llvm::Value* valor = llvm::ConstantFP::get(builder.getDoubleTy(),
                                                           (double)miembro.valor);
                builder.CreateCall(fnAgregar, {celdaEnum, strTipo, strMiembro, valor});
            }
        }
    }

    // Marco de raices de la celda (globales + __repl_resultado, ya en
    // globales_). La sesion mantiene ademas su propio marco con las mismas
    // celdas como marco mas externo del hilo principal (D4).
    std::vector<llvm::Value*> raices;
    raices.reserve(globales_.size());
    for (auto& [nombre, celdaGlobal] : globales_) raices.push_back(celdaGlobal);
    emitirMarcoRaices(builder, *modulo, raices);

    // El prologo limpia el eco anterior: una celda sin expresion final no
    // repite el resultado de la celda previa.
    builder.CreateStore(llvm::Constant::getNullValue(tipoLatValor), resultado);

    std::unordered_map<std::string, llvm::Value*> variables = globales_;
    for (size_t i = opciones.inicioSentenciasCelda; i < acumulado.sentencias.size(); ++i) {
        if (bloqueTerminado(builder)) break;
        capturarResultado_ = opciones.capturarResultado &&
                             i + 1 == acumulado.sentencias.size();
        genSentencia(*acumulado.sentencias[i], builder, *modulo, variables);
        capturarResultado_ = false;
        if (!bloqueTerminado(builder)) emitirRecogerNulo(builder, *modulo);
    }

    if (!bloqueTerminado(builder)) {
        emitirSacarRaices(builder, *modulo);
        builder.CreateRetVoid();
    }

    // PLAN_REPL.md (R3): un modulo invalido es un bug del generador; se
    // devuelve nullptr sin tocar el JIT (la sesion revierte la celda).
    if (llvm::verifyModule(*modulo, &llvm::errs())) return nullptr;
    return modulo;
}
