// test_codegen_llvm.cpp — Fases L2 a L8 de input/PLAN_LLVM.md.
//
// Solo se compila/registra cuando LATINO_LLVM_BACKEND está habilitado (ver
// tests/CMakeLists.txt). No compara texto de C como test_codegen.cpp: valida
// el mecanismo de ABI (Fase L2, Decisión 2 del plan) y el esqueleto de
// expresión/sentencia de GeneradorLLVM (Fases L3-L6) --
//   1. (L2) RuntimeAbiLLVM importa generated/runtime_abi.ll (generado por
//      Clang a partir de tools/abi_probe.c) sin errores.
//   2. (L2) Un módulo que declara funciones del runtime vía RuntimeAbiLLVM y
//      contiene una función trivial que llama a lat_numero/lat_sumar y
//      retorna el resultado pasa llvm::verifyModule.
//   3. (L2) El tamaño/alineación de LatValor calculados por el compilador de
//      C++ del proyecto (sizeof/alignof sobre runtime/latino.h) coinciden
//      con los que Clang le asignó al StructType importado.
//   4. (L3) GeneradorLLVM::genExpr traduce LitNumero/LitCadena/LitLogico/
//      LitNulo a una llamada al constructor de runtime correspondiente, e
//      Identificador a el puntero de su celda ya declarada -- comprobado
//      por subcadena de IR (equivalente a `contiene(...)` de
//      test_codegen.cpp) + `verifyModule` en cada caso.
//   5. (L4) genExpr traduce Binaria/Unaria/PostOperador/Ternaria/
//      AccesoIndice/AccesoMiembro/ListaLiteral/DiccionarioLiteral/VarArgs;
//      declararLocales implementa el hoisting total (alloca en el entry
//      block + lat_nulo()); genAsignacion traduce la sentencia de
//      asignación simple/múltiple/tipada.
//   6. (L5) genSentencia/genBloque traducen control de flujo (Si/osi/sino,
//      Elegir, Mientras, Desde, Repetir, Romper) a basic blocks reales,
//      comprobado por las etiquetas/instrucciones de IR esperadas +
//      verifyModule en cada caso.
//   7. (L6) declararFuncion/genFuncion traducen FuncionDef (con prototipo
//      adelantado, incluida la recursión directa) copiando cada parámetro
//      entrante a una celda local fresca; genSentencia traduce Retornar
//      (con y sin valor, y el "retornar nulo" implícito al final del
//      cuerpo); genExpr traduce Llamada a una función de usuario ya
//      declarada, completando argumentos fijos ausentes con lat_nulo() y
//      empaquetando los variádicos con lat_lista_de.
//   8. (L7) genExpr traduce Llamada a los builtins (escribir/imprimir/...,
//      imprimirf variádica sin celda de retorno porque lat_imprimirf es
//      void), a las 7 bibliotecas vía AccesoMiembro (cadena/lista/dic/mate/
//      sis/archivo/paquete, con cadena.formato variádica) y, para cualquier
//      otro AccesoMiembro, al despacho dinámico uniforme
//      lat_obj_llamar_metodo (métodos de instancia y funciones exportadas de
//      un módulo dinámico cargado con paquete.cargar).
//   9. (L8) recolectarTipos puebla clases_/estructuras_/interfaces_;
//      declararMetodo/genMetodo traducen métodos de instancia y estáticos
//      con la firma empaquetada (sret, nargs, args) -- "este" y cada
//      parámetro se leen con una rama real (nargs > idx) ? args[idx] :
//      lat_nulo(), nunca un acceso directo, porque nargs es un valor de
//      ejecución; genExpr traduce NuevoExpr (ancestría + registro de
//      campos/métodos + constructor), EsExpr (lat_obj_es_instancia +
//      lat_logico) y AccesoEste ("este" en 'variables'), además de resolver
//      NombreClase.metodo(...) como llamada estática directa antes de caer
//      al despacho dinámico; genSentencia traduce LlamadaBase (base(...))
//      resolviendo el constructor de la clase padre.
//   10. (PLAN_FFI.md F6) recolectarExterno puebla funcionesExternas_/
//       bibliotecasEnlazar_; genExpr traduce una Llamada a una función
//       "externo" con su firma C real (declararExterno) y el marshalling de
//       cada argumento vía GEP+load sobre %struct.LatValor (genArgumentoFFI,
//       con una bifurcación real de basic blocks -- no un simple `select`--
//       para el caso "nulo -> puntero NULL"); genSentencia traduce
//       InseguroBloque traduciendo su cuerpo tal cual.
//   11. (PLAN_REPL.md R3) generarCelda: módulo sin main que ejecuta solo las
//       sentencias de la celda; globales nuevas con ExternalLinkage y las de
//       celdas anteriores como declaraciones externas; funciones viejas como
//       `declare` (el JIT las resuelve) y nuevas definidas; símbolos internos
//       (funciones anónimas) prefijados por celda para no colisionar en el
//       JITDylib compartido; `lat_set_args`/`lat_abi_verificar` solo en la
//       primera celda; prólogo escribe nulo en __repl_resultado y el eco de
//       la última ExprSentencia se guarda en __repl_resultado y ans.

#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>

#include <llvm/IR/DataLayout.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/Support/raw_ostream.h>

#include "ast.h"
#include "compiler_llvm.h"
#include "config.h"
#include "recolector_variables.h"
#include "runtime_abi_llvm.h"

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

static std::string irComoTexto(llvm::Module& modulo) {
    std::string texto;
    llvm::raw_string_ostream flujo(texto);
    modulo.print(flujo, nullptr);
    return texto;
}

static bool contiene(const std::string& t, const std::string& sub) {
    if (t.find(sub) != std::string::npos) return true;

    // En SysV, RuntimeAbiLLVM llama a los símbolos reales mediante wrappers
    // internos que adaptan LatValor al ABI indirecto del generador.
    if (sub.find("@lat_") != std::string::npos && sub.find("@lat_fn_") == std::string::npos) {
        std::string wrapper = sub;
        wrapper.replace(wrapper.find("@lat_"), 5, "@__latino_abi_lat_");
        if (t.find(wrapper) != std::string::npos) return true;
    }

    const std::pair<const char*, const char*> variantes[] = {
        {"@lat_lista_de(", "@lat_lista_de_args("},
        {"@lat_dic_de(", "@lat_dic_de_args("},
        {"@lat_imprimirf(", "@lat_imprimirf_args("},
        {"@lat_cadena_formato(", "@lat_cadena_formato_args("},
        {"@lat_obj_llamar_metodo(", "@lat_obj_llamar_metodo_args("},
        {"@lat_obj_llamar_metodo(", "@lat_obj_llamar_metodo_llvm_args("},
        {"@lat_funcion_nueva(", "@lat_funcion_nueva_llvm("},
    };
    for (const auto& variante : variantes) {
        if (sub.find(variante.first) != std::string::npos &&
            t.find(variante.second) != std::string::npos)
            return true;
    }
    return false;
}

static size_t posicionLlamada(const std::string& ir, const std::string& llamada) {
    size_t posicion = ir.find(llamada);
    if (posicion != std::string::npos) return posicion;
    std::string wrapper = llamada;
    size_t inicio = wrapper.find("@lat_");
    if (inicio != std::string::npos) {
        wrapper.replace(inicio, 5, "@__latino_abi_lat_");
        return ir.find(wrapper);
    }
    return std::string::npos;
}

static void verificarModulo(const std::string& nombre, llvm::Module& modulo) {
    std::string errores;
    llvm::raw_string_ostream flujoErrores(errores);
    bool invalido = llvm::verifyModule(modulo, &flujoErrores);
    CHECK(!invalido, nombre << ": el modulo debe pasar verifyModule: " << flujoErrores.str());
}

// Arma un módulo + función vacía con el builder posicionado en su entry
// block, listo para que un test le pida a GeneradorLLVM::genExpr una
// expresión aislada.
static llvm::Function* prepararFuncionDePrueba(llvm::LLVMContext& contexto, llvm::Module& modulo,
                                                llvm::IRBuilder<>& builder, const char* nombre) {
    llvm::FunctionType* tipoFn = llvm::FunctionType::get(builder.getVoidTy(), /*isVarArg=*/false);
    llvm::Function* fn =
        llvm::Function::Create(tipoFn, llvm::Function::ExternalLinkage, nombre, modulo);
    llvm::BasicBlock* entrada = llvm::BasicBlock::Create(contexto, "entrada", fn);
    builder.SetInsertPoint(entrada);
    return fn;
}

// --- Fase L2: mecanismo de ABI ---------------------------------------------

static void prueba_l2_abi_layout_coincide_con_cxx() {
    llvm::LLVMContext contexto;
    RuntimeAbiLLVM abi(contexto, LATINO_RUNTIME_ABI_LL);

    llvm::StructType* tipoLatValor = abi.tipoLatValor();
    CHECK(tipoLatValor != nullptr, "runtime_abi.ll debe definir %struct.LatValor");
    if (!tipoLatValor) return;

    const llvm::DataLayout& dl = abi.moduloOrigen().getDataLayout();
    const llvm::StructLayout* layout = dl.getStructLayout(tipoLatValor);
    CHECK(layout->getSizeInBytes() == sizeof(LatValor),
          "sizeof(LatValor) segun Clang (" << layout->getSizeInBytes()
          << ") != sizeof(LatValor) segun el compilador de C++ (" << sizeof(LatValor) << ")");
    CHECK(dl.getABITypeAlign(tipoLatValor).value() == alignof(LatValor),
          "alineacion de LatValor segun Clang != alineacion segun el compilador de C++");
    CHECK(layout->getElementOffset(0) == offsetof(LatValor, tipo),
          "offset del campo 'tipo' segun Clang != offset segun el compilador de C++");
}

static void prueba_l2_declarar_y_llamar_runtime() {
    llvm::LLVMContext contexto;
    RuntimeAbiLLVM abi(contexto, LATINO_RUNTIME_ABI_LL);
    llvm::StructType* tipoLatValor = abi.tipoLatValor();
    if (!tipoLatValor) return;

    llvm::Module modulo("l2_declarar_y_llamar", contexto);
    llvm::Function* fnNumero = abi.declarar(modulo, "lat_numero");
    llvm::Function* fnSumar = abi.declarar(modulo, "lat_sumar");
    CHECK(fnNumero != nullptr, "lat_numero debe existir en runtime_abi.ll");
    CHECK(fnSumar != nullptr, "lat_sumar debe existir en runtime_abi.ll");
    CHECK(modulo.getFunction("lat_numero") == fnNumero ||
              modulo.getFunction("__latino_abi_lat_numero") == fnNumero,
          "declarar() debe insertar la funcion en el modulo destino");
    if (!fnNumero || !fnSumar) return;

    llvm::IRBuilder<> builder(contexto);
    // Retorna i32 (no void, como prepararFuncionDePrueba): se construye a
    // mano en vez de reusar el helper.
    llvm::FunctionType* tipoTrivial = llvm::FunctionType::get(builder.getInt32Ty(), false);
    llvm::Function* sumar = llvm::Function::Create(
        tipoTrivial, llvm::Function::ExternalLinkage, "sumar_5_y_3", modulo);
    llvm::BasicBlock* entrada = llvm::BasicBlock::Create(contexto, "entrada", sumar);
    builder.SetInsertPoint(entrada);

    llvm::AllocaInst* a = builder.CreateAlloca(tipoLatValor, nullptr, "a");
    llvm::AllocaInst* b = builder.CreateAlloca(tipoLatValor, nullptr, "b");
    llvm::AllocaInst* c = builder.CreateAlloca(tipoLatValor, nullptr, "c");

    // lat_numero(sret a, 5.0); lat_numero(sret b, 3.0); lat_sumar(sret c, a, b);
    builder.CreateCall(fnNumero, {a, llvm::ConstantFP::get(builder.getDoubleTy(), 5.0)});
    builder.CreateCall(fnNumero, {b, llvm::ConstantFP::get(builder.getDoubleTy(), 3.0)});
    builder.CreateCall(fnSumar, {c, a, b});

    // El campo numérico ('como.numero', un double) vive en el segundo
    // elemento del struct importado -- nunca asumido a mano: es el mismo
    // StructType que Clang derivó para el runtime real.
    llvm::Value* punteroNumero = builder.CreateStructGEP(tipoLatValor, c, 1, "num_ptr");
    llvm::Value* numero = builder.CreateLoad(builder.getDoubleTy(), punteroNumero, "num");
    llvm::Value* numeroI32 = builder.CreateFPToSI(numero, builder.getInt32Ty(), "num_i32");
    builder.CreateRet(numeroI32);

    verificarModulo("l2_declarar_y_llamar", modulo);
}

// --- Fase L3: tipos, literales y esqueleto de expresión --------------------

static void prueba_l3_lit_numero(GeneradorLLVM& gen) {
    llvm::Module modulo("l3_lit_numero", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    LitNumero lit;
    lit.valor = 42.0;
    llvm::Value* celda = gen.genExpr(lit, builder, modulo);
    CHECK(celda != nullptr, "LitNumero debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_numero("), "debe llamar a lat_numero\n" << ir);
    CHECK(contiene(ir, "4.200000e+01"), "debe pasar 42.0 como argumento\n" << ir);
    verificarModulo("l3_lit_numero", modulo);
}

static void prueba_l3_lit_cadena(GeneradorLLVM& gen) {
    llvm::Module modulo("l3_lit_cadena", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    LitCadena lit;
    lit.valor = "hola";
    llvm::Value* celda = gen.genExpr(lit, builder, modulo);
    CHECK(celda != nullptr, "LitCadena debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_cadena("), "debe llamar a lat_cadena\n" << ir);
    CHECK(contiene(ir, "c\"hola\\00\""), "debe incrustar el contenido literal 'hola'\n" << ir);
    verificarModulo("l3_lit_cadena", modulo);
}

static void prueba_l3_lit_logico(GeneradorLLVM& gen) {
    llvm::Module modulo("l3_lit_logico", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    LitLogico litCierto;
    litCierto.valor = true;
    CHECK(gen.genExpr(litCierto, builder, modulo) != nullptr, "LitLogico(cierto) debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_logico(") && contiene(ir, "i32 1"),
          "debe llamar a lat_logico(1) para 'cierto'\n" << ir);
    verificarModulo("l3_lit_logico", modulo);
}

static void prueba_l3_lit_nulo(GeneradorLLVM& gen) {
    llvm::Module modulo("l3_lit_nulo", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    LitNulo lit;
    CHECK(gen.genExpr(lit, builder, modulo) != nullptr, "LitNulo debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_nulo("), "debe llamar a lat_nulo\n" << ir);
    verificarModulo("l3_lit_nulo", modulo);
}

static void prueba_l3_identificador(GeneradorLLVM& gen) {
    llvm::Module modulo("l3_identificador", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* celdaX = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "v_x");
    std::unordered_map<std::string, llvm::Value*> variables{{"x", celdaX}};

    Identificador id;
    id.nombre = "x";
    llvm::Value* resultado = gen.genExpr(id, builder, modulo, variables);
    CHECK(resultado == celdaX,
          "Identificador debe devolver el puntero de su celda ya declarada, sin CreateLoad");

    Identificador desconocido;
    desconocido.nombre = "no_existe";
    CHECK(gen.genExpr(desconocido, builder, modulo, variables) == nullptr,
          "un identificador no declarado debe devolver nullptr");

    builder.CreateRetVoid();
    verificarModulo("l3_identificador", modulo);
}

// --- Fase L4: expresiones compuestas, hoisting y asignación ---------------

static ExprPtr litNumero(double v) {
    auto n = std::make_unique<LitNumero>();
    n->valor = v;
    return n;
}

static ExprPtr identificador(const std::string& nombre) {
    auto id = std::make_unique<Identificador>();
    id->nombre = nombre;
    return id;
}

static void prueba_l4_binaria(GeneradorLLVM& gen) {
    llvm::Module modulo("l4_binaria", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    Binaria bin;
    bin.op = "+";
    bin.izq = litNumero(2);
    bin.der = litNumero(3);
    llvm::Value* celda = gen.genExpr(bin, builder, modulo);
    CHECK(celda != nullptr, "Binaria debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_sumar("), "'+' debe llamar a lat_sumar\n" << ir);
    verificarModulo("l4_binaria", modulo);
}

static void prueba_l4_binaria_op_desconocido(GeneradorLLVM& gen) {
    llvm::Module modulo("l4_binaria_desconocido", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    Binaria bin;
    bin.op = "###";
    bin.izq = litNumero(1);
    bin.der = litNumero(1);
    CHECK(gen.genExpr(bin, builder, modulo) == nullptr,
          "un operador binario desconocido debe devolver nullptr");
}

static void prueba_l4_unaria(GeneradorLLVM& gen) {
    llvm::Module modulo("l4_unaria", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    Unaria neg;
    neg.op = "-";
    neg.operando = litNumero(5);
    CHECK(gen.genExpr(neg, builder, modulo) != nullptr, "Unaria debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_negar("), "'-x' debe llamar a lat_negar\n" << ir);
    verificarModulo("l4_unaria", modulo);
}

static void prueba_l4_post_operador(GeneradorLLVM& gen) {
    llvm::Module modulo("l4_post_operador", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* celdaX = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "v_x");
    std::unordered_map<std::string, llvm::Value*> variables{{"x", celdaX}};

    PostOperador incr;
    incr.op = "++";
    incr.operando = identificador("x");
    llvm::Value* resultado = gen.genExpr(incr, builder, modulo, variables);
    CHECK(resultado == celdaX,
          "i++ debe devolver la MISMA celda de la variable (ya actualizada), no una copia");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_sumar("), "i++ debe llamar a lat_sumar\n" << ir);
    CHECK(contiene(ir, "call void @lat_numero("), "i++ debe construir el literal 1\n" << ir);
    verificarModulo("l4_post_operador", modulo);
}

static void prueba_l4_ternaria(GeneradorLLVM& gen) {
    llvm::Module modulo("l4_ternaria", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    Ternaria tern;
    tern.condicion = std::make_unique<LitLogico>();
    static_cast<LitLogico&>(*tern.condicion).valor = true;
    tern.siCierto = litNumero(1);
    tern.siFalso = litNumero(2);
    llvm::Value* resultado = gen.genExpr(tern, builder, modulo);
    CHECK(resultado != nullptr, "Ternaria debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call i32 @lat_es_verdadero("), "debe evaluar la condicion\n" << ir);
    CHECK(contiene(ir, "tern_cierto:") && contiene(ir, "tern_falso:") && contiene(ir, "tern_fin:"),
          "debe emitir basic blocks separados por rama (evaluacion perezosa)\n" << ir);
    verificarModulo("l4_ternaria", modulo);
}

static void prueba_l4_acceso_indice(GeneradorLLVM& gen) {
    llvm::Module modulo("l4_acceso_indice", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* celdaLista = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "v_lista");
    std::unordered_map<std::string, llvm::Value*> variables{{"lista", celdaLista}};

    AccesoIndice acceso;
    acceso.objeto = identificador("lista");
    acceso.indice = litNumero(0);
    CHECK(gen.genExpr(acceso, builder, modulo, variables) != nullptr,
          "AccesoIndice debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_obtener_indice("),
          "objeto[indice] debe llamar a lat_obtener_indice\n" << ir);
    verificarModulo("l4_acceso_indice", modulo);
}

static void prueba_l4_acceso_miembro(GeneradorLLVM& gen) {
    llvm::Module modulo("l4_acceso_miembro", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* celdaObj = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "v_obj");
    std::unordered_map<std::string, llvm::Value*> variables{{"obj", celdaObj}};

    AccesoMiembro acceso;
    acceso.objeto = identificador("obj");
    acceso.miembro = "campo";
    CHECK(gen.genExpr(acceso, builder, modulo, variables) != nullptr,
          "AccesoMiembro debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "c\"campo\\00\""), "debe incrustar el nombre del miembro\n" << ir);
    CHECK(contiene(ir, "call void @lat_cadena("), "debe construir la clave como cadena\n" << ir);
    CHECK(contiene(ir, "call void @lat_obtener_miembro("),
          "objeto.miembro debe llamar a lat_obtener_miembro\n" << ir);
    verificarModulo("l4_acceso_miembro", modulo);
}

static void prueba_l4_lista_literal(GeneradorLLVM& gen) {
    llvm::Module modulo("l4_lista_literal", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    ListaLiteral lista;
    lista.elementos.push_back(litNumero(1));
    lista.elementos.push_back(litNumero(2));
    CHECK(gen.genExpr(lista, builder, modulo) != nullptr, "ListaLiteral debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "@lat_lista_de("), "[a, b] debe llamar a lat_lista_de\n" << ir);
    CHECK(contiene(ir, "i64 2"), "debe pasar el conteo de elementos\n" << ir);
    verificarModulo("l4_lista_literal", modulo);
}

static void prueba_l4_lista_literal_resto(GeneradorLLVM& gen) {
    llvm::Module modulo("l4_lista_literal_resto", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* celdaResto = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "lat_resto");
    std::unordered_map<std::string, llvm::Value*> variables{{"lat_resto", celdaResto}};

    ListaLiteral lista;
    lista.elementos.push_back(std::make_unique<VarArgs>());
    llvm::Value* resultado = gen.genExpr(lista, builder, modulo, variables);
    CHECK(resultado == celdaResto,
          "[...] debe devolver directamente la celda de 'lat_resto', sin llamar a lat_lista_de");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(!contiene(ir, "lat_lista_de"), "[...] no debe llamar a lat_lista_de\n" << ir);
    verificarModulo("l4_lista_literal_resto", modulo);
}

static void prueba_l4_dic_literal(GeneradorLLVM& gen) {
    llvm::Module modulo("l4_dic_literal", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    DiccionarioLiteral dic;
    ParDic par;
    par.clave = std::make_unique<LitCadena>();
    static_cast<LitCadena&>(*par.clave).valor = "a";
    par.valor = litNumero(1);
    dic.pares.push_back(std::move(par));
    CHECK(gen.genExpr(dic, builder, modulo) != nullptr, "DiccionarioLiteral debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "@lat_dic_de("), "{a: 1} debe llamar a lat_dic_de\n" << ir);
    CHECK(contiene(ir, "i64 1"), "debe pasar el conteo de pares\n" << ir);
    verificarModulo("l4_dic_literal", modulo);
}

static void prueba_l4_declarar_locales(GeneradorLLVM& gen) {
    llvm::Module modulo("l4_declarar_locales", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    auto asign = std::make_unique<Asignacion>();
    asign->destinos.push_back(identificador("x"));
    asign->valores.push_back(litNumero(1));
    ListaSent cuerpo;
    cuerpo.push_back(std::move(asign));

    std::set<std::string> nombres;
    recolectarVariables(cuerpo, nombres, {});
    CHECK(nombres.size() == 1 && nombres.count("x") == 1,
          "recolectarVariables debe encontrar 'x' en el cuerpo");

    auto variables = gen.declararLocales(nombres, builder, modulo);
    CHECK(variables.count("x") == 1, "declararLocales debe declarar una celda para 'x'");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "alloca %struct.LatValor"), "debe emitir un alloca de %struct.LatValor\n" << ir);
    CHECK(contiene(ir, "call void @lat_nulo("), "debe inicializar la celda con lat_nulo()\n" << ir);
    verificarModulo("l4_declarar_locales", modulo);
}

static void prueba_l4_asignacion_simple(GeneradorLLVM& gen) {
    llvm::Module modulo("l4_asignacion_simple", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* celdaX = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "v_x");
    std::unordered_map<std::string, llvm::Value*> variables{{"x", celdaX}};

    Asignacion asign;
    asign.destinos.push_back(identificador("x"));
    asign.valores.push_back(litNumero(42));
    gen.genAsignacion(asign, builder, modulo, variables);
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_numero("), "debe evaluar el literal 42\n" << ir);
    CHECK(contiene(ir, "store %struct.LatValor"), "debe copiar el valor a la celda de 'x'\n" << ir);
    verificarModulo("l4_asignacion_simple", modulo);
}

static void prueba_l4_asignacion_tipada(GeneradorLLVM& gen) {
    llvm::Module modulo("l4_asignacion_tipada", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* celdaX = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "v_x");
    std::unordered_map<std::string, llvm::Value*> variables{{"x", celdaX}};

    Asignacion asign;
    asign.linea = 7;
    asign.destinos.push_back(identificador("x"));
    asign.valores.push_back(litNumero(5));
    asign.tiposDestino.push_back(TipoAnotado::Numero);
    gen.genAsignacion(asign, builder, modulo, variables);
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_verificar_tipo("),
          "una asignacion con tipo anotado debe llamar a lat_verificar_tipo\n" << ir);
    CHECK(contiene(ir, "i32 " + std::to_string(static_cast<int>(LAT_NUMERO))),
          "debe pasar LAT_NUMERO como tipo esperado\n" << ir);
    CHECK(contiene(ir, "i32 7"), "debe pasar el numero de linea\n" << ir);
    verificarModulo("l4_asignacion_tipada", modulo);
}

static void prueba_l4_asignacion_multiple(GeneradorLLVM& gen) {
    llvm::Module modulo("l4_asignacion_multiple", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* celdaA = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "v_a");
    llvm::Value* celdaB = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "v_b");
    std::unordered_map<std::string, llvm::Value*> variables{{"a", celdaA}, {"b", celdaB}};

    // a, b = b, a  -- ejercita el orden "evaluar todo antes de asignar nada"
    // (si se asignara en el mismo orden en que se evalua, la segunda
    // asignacion leeria el valor ya sobrescrito de 'a').
    Asignacion asign;
    asign.destinos.push_back(identificador("a"));
    asign.destinos.push_back(identificador("b"));
    asign.valores.push_back(identificador("b"));
    asign.valores.push_back(identificador("a"));
    gen.genAsignacion(asign, builder, modulo, variables);
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    // LLVM sufija con "1" el segundo alloca que pide el mismo nombre base
    // dentro de la misma función -- su presencia confirma que se crearon DOS
    // celdas temporales distintas (una por valor) antes de asignar ningún
    // destino, no una sola reutilizada.
    CHECK(contiene(ir, "%asig_tmp =") && contiene(ir, "%asig_tmp1 ="),
          "debe evaluar ambos valores a celdas temporales distintas antes de asignar\n" << ir);
    verificarModulo("l4_asignacion_multiple", modulo);
}

// --- Fase L5: control de flujo ----------------------------------------------

static ExprPtr litLogico(bool v) {
    auto l = std::make_unique<LitLogico>();
    l->valor = v;
    return l;
}

static ExprPtr binaria(const std::string& op, ExprPtr izq, ExprPtr der) {
    auto b = std::make_unique<Binaria>();
    b->op = op;
    b->izq = std::move(izq);
    b->der = std::move(der);
    return b;
}

static SentPtr asignacionSimple(const std::string& nombre, ExprPtr valor) {
    auto a = std::make_unique<Asignacion>();
    a->destinos.push_back(identificador(nombre));
    a->valores.push_back(std::move(valor));
    return a;
}

static SentPtr exprSentencia(ExprPtr expr) {
    auto es = std::make_unique<ExprSentencia>();
    es->expr = std::move(expr);
    return es;
}

static ListaSent bloqueDeUno(SentPtr s) {
    ListaSent l;
    l.push_back(std::move(s));
    return l;
}

static ExprPtr postOperador(const std::string& op, const std::string& nombre) {
    auto p = std::make_unique<PostOperador>();
    p->op = op;
    p->operando = identificador(nombre);
    return p;
}

static void prueba_l5_si_sino(GeneradorLLVM& gen) {
    llvm::Module modulo("l5_si_sino", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* celdaX = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "v_x");
    std::unordered_map<std::string, llvm::Value*> variables{{"x", celdaX}};

    Si si;
    si.condicion = litLogico(true);
    si.entonces = bloqueDeUno(asignacionSimple("x", litNumero(1)));
    si.tieneSino = true;
    si.sino = bloqueDeUno(asignacionSimple("x", litNumero(2)));
    gen.genSentencia(si, builder, modulo, variables);
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "si_entonces:") && contiene(ir, "si_siguiente:") && contiene(ir, "si_fin:"),
          "Si/sino debe emitir basic blocks separados por rama\n" << ir);
    CHECK(contiene(ir, "call i32 @lat_es_verdadero("), "debe evaluar la condicion\n" << ir);
    verificarModulo("l5_si_sino", modulo);
}

static void prueba_l5_si_osi(GeneradorLLVM& gen) {
    llvm::Module modulo("l5_si_osi", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* celdaX = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "v_x");
    std::unordered_map<std::string, llvm::Value*> variables{{"x", celdaX}};

    Si si;
    si.condicion = litLogico(false);
    si.entonces = bloqueDeUno(asignacionSimple("x", litNumero(1)));
    RamaOsi rama;
    rama.condicion = litLogico(true);
    rama.cuerpo = bloqueDeUno(asignacionSimple("x", litNumero(2)));
    si.osis.push_back(std::move(rama));
    gen.genSentencia(si, builder, modulo, variables);
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "si_osi:"), "una rama 'osi' debe emitir su propio basic block\n" << ir);
    verificarModulo("l5_si_osi", modulo);
}

static void prueba_l5_elegir(GeneradorLLVM& gen) {
    llvm::Module modulo("l5_elegir", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* celdaX = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "v_x");
    std::unordered_map<std::string, llvm::Value*> variables{{"x", celdaX}};

    Elegir el;
    el.opcion = litNumero(1);
    CasoElegir caso;
    caso.valores.push_back(litNumero(1));
    caso.cuerpo = bloqueDeUno(asignacionSimple("x", litNumero(10)));
    el.casos.push_back(std::move(caso));
    el.tieneDefecto = true;
    el.defecto = bloqueDeUno(asignacionSimple("x", litNumero(99)));
    gen.genSentencia(el, builder, modulo, variables);
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_igual("), "cada caso debe comparar con lat_igual\n" << ir);
    CHECK(contiene(ir, "elegir_caso:") && contiene(ir, "elegir_siguiente:") &&
              contiene(ir, "elegir_fin:"),
          "debe emitir basic blocks para caso/siguiente/fin (nunca un switch nativo)\n" << ir);
    CHECK(!contiene(ir, "switch "), "Elegir nunca debe usar SwitchInst nativo de LLVM\n" << ir);
    verificarModulo("l5_elegir", modulo);
}

static void prueba_l5_mientras(GeneradorLLVM& gen) {
    llvm::Module modulo("l5_mientras", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* celdaX = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "v_x");
    std::unordered_map<std::string, llvm::Value*> variables{{"x", celdaX}};

    Mientras mi;
    mi.condicion = litLogico(true);
    mi.cuerpo = bloqueDeUno(asignacionSimple("x", litNumero(1)));
    gen.genSentencia(mi, builder, modulo, variables);
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "mientras_header:") && contiene(ir, "mientras_cuerpo:") &&
              contiene(ir, "mientras_fin:"),
          "Mientras debe emitir header/cuerpo/fin\n" << ir);
    CHECK(contiene(ir, "br label %mientras_header"),
          "el cuerpo debe volver a evaluar la condicion (salto de vuelta al header)\n" << ir);
    verificarModulo("l5_mientras", modulo);
}

static void prueba_l5_mientras_romper(GeneradorLLVM& gen) {
    llvm::Module modulo("l5_mientras_romper", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* celdaX = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "v_x");
    std::unordered_map<std::string, llvm::Value*> variables{{"x", celdaX}};

    Mientras mi;
    mi.condicion = litLogico(true);
    mi.cuerpo.push_back(std::make_unique<Romper>());
    // Código muerto tras 'romper': genBloque no debe traducirlo (y no debe
    // insertar nada tras el terminador que ya emitió Romper).
    mi.cuerpo.push_back(asignacionSimple("x", litNumero(99)));
    gen.genSentencia(mi, builder, modulo, variables);
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "br label %mientras_fin"),
          "'romper' debe saltar directo al bloque de salida del bucle\n" << ir);
    CHECK(!contiene(ir, "9.900000e+01"),
          "la asignacion tras 'romper' es codigo muerto y no debe traducirse\n" << ir);
    verificarModulo("l5_mientras_romper", modulo);
}

static void prueba_l5_desde(GeneradorLLVM& gen) {
    llvm::Module modulo("l5_desde", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* celdaI = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "v_i");
    std::unordered_map<std::string, llvm::Value*> variables{{"i", celdaI}};

    Desde de;
    de.inicio = asignacionSimple("i", litNumero(0));
    de.condicion = binaria("<=", identificador("i"), litNumero(10));
    de.incremento = exprSentencia(postOperador("++", "i"));
    gen.genSentencia(de, builder, modulo, variables);
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "desde_header:") && contiene(ir, "desde_cuerpo:") &&
              contiene(ir, "desde_incremento:") && contiene(ir, "desde_fin:"),
          "Desde debe emitir header/cuerpo/incremento/fin\n" << ir);
    CHECK(contiene(ir, "call void @lat_menor_igual("), "la condicion debe usar lat_menor_igual\n" << ir);
    verificarModulo("l5_desde", modulo);
}

static void prueba_l5_desde_romper(GeneradorLLVM& gen) {
    llvm::Module modulo("l5_desde_romper", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* celdaI = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "v_i");
    std::unordered_map<std::string, llvm::Value*> variables{{"i", celdaI}};

    Desde de;
    de.inicio = asignacionSimple("i", litNumero(0));
    de.condicion = litLogico(true);
    de.incremento = exprSentencia(postOperador("++", "i"));
    de.cuerpo.push_back(std::make_unique<Romper>());
    gen.genSentencia(de, builder, modulo, variables);
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    // 'romper' salta directo a desde_fin -- el salto SIN condicion (no el
    // "label %desde_fin" que aparece como uno de los dos destinos del
    // CreateCondBr del header) confirma que se salta el incremento.
    CHECK(contiene(ir, "br label %desde_fin"),
          "'romper' dentro de Desde debe saltar directo a desde_fin, saltandose el incremento\n"
              << ir);
    verificarModulo("l5_desde_romper", modulo);
}

static void prueba_l5_para_rango_y_romper(GeneradorLLVM& gen) {
    llvm::Module modulo("l5_para_rango", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* celdaI = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "v_i");
    std::unordered_map<std::string, llvm::Value*> variables{{"i", celdaI}};

    auto rango = std::make_unique<Llamada>();
    rango->destino = identificador("rango");
    rango->argumentos.push_back(litNumero(1));
    rango->argumentos.push_back(litNumero(10));
    rango->argumentos.push_back(litNumero(2));
    Para para;
    para.variable = "i";
    para.iterable = std::move(rango);
    para.cuerpo.push_back(std::make_unique<Romper>());

    gen.genSentencia(para, builder, modulo, variables);
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_rango("),
          "rango debe llamarse usando el ABI runtime importado\n" << ir);
    CHECK(contiene(ir, "para_header:") && contiene(ir, "para_cuerpo:") &&
              contiene(ir, "para_siguiente:") && contiene(ir, "para_fin:"),
          "Para debe generar header/cuerpo/latch/salida\n" << ir);
    CHECK(contiene(ir, "call i32 @lat_rango_contiene(") &&
              contiene(ir, "call void @lat_rango_siguiente("),
          "Para debe usar los helpers de iteración lazy del runtime\n" << ir);
    CHECK(contiene(ir, "br label %para_fin"),
          "romper en Para debe saltar directamente a la salida\n" << ir);
    verificarModulo("l5_para_rango", modulo);
}

static void prueba_l5_repetir(GeneradorLLVM& gen) {
    llvm::Module modulo("l5_repetir", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* celdaX = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "v_x");
    std::unordered_map<std::string, llvm::Value*> variables{{"x", celdaX}};

    Repetir re;
    re.cuerpo = bloqueDeUno(asignacionSimple("x", litNumero(1)));
    re.condicionHasta = litLogico(false);
    gen.genSentencia(re, builder, modulo, variables);
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "repetir_cuerpo:") && contiene(ir, "repetir_condicion:") &&
              contiene(ir, "repetir_fin:"),
          "Repetir debe emitir cuerpo/condicion/fin\n" << ir);
    // "repetir ... hasta cond" ejecuta el cuerpo al menos una vez SIEMPRE
    // (a diferencia de Mientras): el primer salto hacia el cuerpo debe ser
    // incondicional (nunca "repetir_condicion" antes de "repetir_cuerpo"),
    // sin pasar primero por una comprobación de condición. El único salto
    // incondicional ("br label ...", sin "i1") hacia repetir_cuerpo en todo
    // el IR es el que sale de 'entrada' -- el que vuelve a repetir el
    // cuerpo pasa siempre por la comprobación condicional en
    // repetir_condicion.
    CHECK(contiene(ir, "br label %repetir_cuerpo"),
          "el cuerpo debe ejecutarse una primera vez sin comprobar la condicion antes\n" << ir);
    verificarModulo("l5_repetir", modulo);
}

static void prueba_l5_romper_sin_bucle_no_crashea(GeneradorLLVM& gen) {
    llvm::Module modulo("l5_romper_sin_bucle", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    Romper romper;
    gen.genSentencia(romper, builder, modulo, {});
    CHECK(builder.GetInsertBlock()->getTerminator() == nullptr,
          "un 'romper' sin bucle contenedor no debe emitir ningun salto");
    builder.CreateRetVoid();
    verificarModulo("l5_romper_sin_bucle", modulo);
}

static void prueba_l5_si_anidado_en_mientras(GeneradorLLVM& gen) {
    llvm::Module modulo("l5_si_anidado_en_mientras", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* celdaX = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "v_x");
    std::unordered_map<std::string, llvm::Value*> variables{{"x", celdaX}};

    // mientras cierto
    //   si x == 1
    //     romper
    //   fin
    //   x = 2
    // fin
    // -- el 'romper' vive DENTRO de un Si anidado, no directamente en el
    // cuerpo del bucle; comprueba que la pila de salidas de bucle es
    // visible a través de un nivel de anidamiento y que, tras el Si (cuyo
    // bloque de fusion "si_fin" no queda terminado por la rama que no tomó
    // el romper), la sentencia "x = 2" sigue traduciendose con normalidad.
    auto si = std::make_unique<Si>();
    si->condicion = binaria("==", identificador("x"), litNumero(1));
    si->entonces = bloqueDeUno(std::make_unique<Romper>());

    Mientras mi;
    mi.condicion = litLogico(true);
    mi.cuerpo.push_back(std::move(si));
    mi.cuerpo.push_back(asignacionSimple("x", litNumero(2)));
    gen.genSentencia(mi, builder, modulo, variables);
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "br label %mientras_fin"),
          "el 'romper' anidado en el Si debe seguir apuntando a la salida del Mientras\n" << ir);
    CHECK(contiene(ir, "2.000000e+00"),
          "la sentencia despues del Si (fuera de la rama que rompio) debe traducirse\n" << ir);
    verificarModulo("l5_si_anidado_en_mientras", modulo);
}

// --- Fase L6: funciones de usuario y variádica ------------------------------

static SentPtr retornar(ExprPtr valor) {
    auto r = std::make_unique<Retornar>();
    r->valores.push_back(std::move(valor));
    return r;
}

static ExprPtr llamada(const std::string& nombre, std::vector<ExprPtr> args) {
    auto ll = std::make_unique<Llamada>();
    ll->destino = identificador(nombre);
    for (auto& a : args) ll->argumentos.push_back(std::move(a));
    return ll;
}

static void prueba_l6_funcion_simple_con_retorno(GeneradorLLVM& gen) {
    llvm::Module modulo("l6_funcion_simple", gen.contexto());

    FuncionDef f;
    f.nombre = "doble";
    f.parametros.push_back(ParamFuncion{"n"});
    f.cuerpo.push_back(retornar(binaria("+", identificador("n"), identificador("n"))));

    gen.genFuncion(f, modulo);

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "define internal void @lat_fn_doble("),
          "debe definir la funcion con linkage interno\n" << ir);
    CHECK(contiene(ir, "sret(%struct.LatValor)"),
          "el primer parametro debe llevar el atributo sret\n" << ir);
    CHECK(contiene(ir, "call void @lat_sumar("), "el cuerpo debe traducir n + n\n" << ir);
    CHECK(contiene(ir, "ret void"), "debe terminar con ret void (convencion sret)\n" << ir);
    verificarModulo("l6_funcion_simple", modulo);
}

static void prueba_l6_retornar_sin_valor(GeneradorLLVM& gen) {
    llvm::Module modulo("l6_retornar_sin_valor", gen.contexto());

    FuncionDef f;
    f.nombre = "vacia";
    f.cuerpo.push_back(retornar(nullptr));

    gen.genFuncion(f, modulo);

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "define internal void @lat_fn_vacia("), "debe definir la funcion\n" << ir);
    CHECK(contiene(ir, "call void @lat_nulo("),
          "'retornar' sin valor debe llenar la celda de retorno con lat_nulo()\n" << ir);
    verificarModulo("l6_retornar_sin_valor", modulo);
}

static void prueba_l6_retornar_implicito_al_final(GeneradorLLVM& gen) {
    llvm::Module modulo("l6_retornar_implicito", gen.contexto());

    FuncionDef f;
    f.nombre = "sinRetornoExplicito";
    f.parametros.push_back(ParamFuncion{"x"});
    f.cuerpo.push_back(asignacionSimple("x", litNumero(1)));

    gen.genFuncion(f, modulo);

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_nulo("),
          "sin 'retornar' explicito debe emitirse un retorno nulo implicito al final\n" << ir);
    CHECK(contiene(ir, "ret void"), "debe cerrar con ret void\n" << ir);
    verificarModulo("l6_retornar_implicito", modulo);
}

static void prueba_l6_llamada_argumentos_faltantes_se_completan_con_nulo(GeneradorLLVM& gen) {
    llvm::Module modulo("l6_llamada_args_faltantes", gen.contexto());

    FuncionDef f;
    f.nombre = "suma2";
    f.parametros.push_back(ParamFuncion{"a"});
    f.parametros.push_back(ParamFuncion{"b"});
    f.cuerpo.push_back(retornar(binaria("+", identificador("a"), identificador("b"))));
    gen.genFuncion(f, modulo);

    llvm::IRBuilder<> builder(gen.contexto());
    llvm::Function* llamador = prepararFuncionDePrueba(gen.contexto(), modulo, builder, "llamador");
    (void)llamador;

    std::vector<ExprPtr> args;
    args.push_back(litNumero(1));  // falta el segundo argumento -> se completa con lat_nulo()
    llvm::Value* resultado = gen.genExpr(*llamada("suma2", std::move(args)), builder, modulo);
    CHECK(resultado != nullptr, "la llamada a una funcion de usuario debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_nulo("),
          "el argumento faltante debe completarse con lat_nulo()\n" << ir);
    CHECK(contiene(ir, "call void @lat_fn_suma2("), "debe llamar a la funcion de usuario\n" << ir);
    verificarModulo("l6_llamada_args_faltantes", modulo);
}

static void prueba_l6_llamada_funcion_variadica(GeneradorLLVM& gen) {
    llvm::Module modulo("l6_llamada_variadica", gen.contexto());

    FuncionDef f;
    f.nombre = "sumaTodo";
    f.variadico = true;
    f.cuerpo.push_back(retornar(nullptr));
    gen.genFuncion(f, modulo);

    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "llamador");

    std::vector<ExprPtr> args;
    args.push_back(litNumero(1));
    args.push_back(litNumero(2));
    args.push_back(litNumero(3));
    llvm::Value* resultado = gen.genExpr(*llamada("sumaTodo", std::move(args)), builder, modulo);
    CHECK(resultado != nullptr, "la llamada a una funcion variadica debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "@lat_lista_de("),
          "los argumentos sobrantes deben empaquetarse con lat_lista_de\n" << ir);
    CHECK(contiene(ir, "call void @lat_fn_sumaTodo("),
          "debe llamar a la funcion variadica con la lista ya empaquetada\n" << ir);
    verificarModulo("l6_llamada_variadica", modulo);
}

static void prueba_l6_recursion_directa(GeneradorLLVM& gen) {
    llvm::Module modulo("l6_recursion_directa", gen.contexto());

    // funcion fact(n)
    //   si n <= 1
    //     retornar 1
    //   sino
    //     retornar n * fact(n - 1)
    //   fin
    // fin
    FuncionDef f;
    f.nombre = "fact";
    f.parametros.push_back(ParamFuncion{"n"});

    auto si = std::make_unique<Si>();
    si->condicion = binaria("<=", identificador("n"), litNumero(1));
    si->entonces = bloqueDeUno(retornar(litNumero(1)));
    si->tieneSino = true;
    std::vector<ExprPtr> argsRecursivos;
    argsRecursivos.push_back(binaria("-", identificador("n"), litNumero(1)));
    si->sino = bloqueDeUno(
        retornar(binaria("*", identificador("n"), llamada("fact", std::move(argsRecursivos)))));
    f.cuerpo.push_back(std::move(si));

    // declararFuncion(f) registra "fact" ANTES de traducir el cuerpo -- por
    // eso la llamada recursiva dentro del propio cuerpo puede resolverse:
    // sin el prototipo adelantado, genExpr(Llamada) no encontraria "fact" en
    // funciones_ todavia y devolveria nullptr.
    gen.genFuncion(f, modulo);

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "define internal void @lat_fn_fact("), "debe definir fact\n" << ir);
    CHECK(contiene(ir, "call void @lat_fn_fact("),
          "el cuerpo de fact debe poder llamarse a si misma (recursion directa)\n" << ir);
    verificarModulo("l6_recursion_directa", modulo);
}

static void prueba_l6_genFuncion_no_duplica_cuerpo(GeneradorLLVM& gen) {
    llvm::Module modulo("l6_no_duplica_cuerpo", gen.contexto());

    FuncionDef f;
    f.nombre = "unaVez";
    f.cuerpo.push_back(retornar(litNumero(1)));

    gen.genFuncion(f, modulo);
    gen.genFuncion(f, modulo);  // segunda llamada: no debe generar un segundo cuerpo.

    std::string ir = irComoTexto(modulo);
    size_t primera = ir.find("define internal void @lat_fn_unaVez(");
    CHECK(primera != std::string::npos, "debe existir una definicion de lat_fn_unaVez\n" << ir);
    size_t segunda = ir.find("define internal void @lat_fn_unaVez(", primera + 1);
    CHECK(segunda == std::string::npos,
          "una segunda llamada a genFuncion no debe duplicar el cuerpo\n" << ir);
    verificarModulo("l6_no_duplica_cuerpo", modulo);
}

static void prueba_l6_retornar_sin_funcion_no_crashea(GeneradorLLVM& gen) {
    llvm::Module modulo("l6_retornar_sin_funcion", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    // Sin una llamada a genFuncion en curso, celdaRetorno_ debe estar en su
    // valor por defecto (nullptr) -- 'retornar' aqui no deberia ocurrir con
    // AST real (el analizador semantico ya lo exige dentro de una funcion),
    // pero no debe emitir ningun salto ni crashear, igual que 'romper' sin
    // bucle contenedor.
    gen.genSentencia(*retornar(litNumero(1)), builder, modulo, {});
    CHECK(builder.GetInsertBlock()->getTerminator() == nullptr,
          "un 'retornar' sin funcion contenedora no debe emitir ningun terminador");
    builder.CreateRetVoid();
    verificarModulo("l6_retornar_sin_funcion", modulo);
}

// --- Fase L7: llamadas a runtime y librerias (FFI) --------------------------

static ExprPtr litCadena(const std::string& v) {
    auto l = std::make_unique<LitCadena>();
    l->valor = v;
    return l;
}

static ExprPtr accesoMiembro(ExprPtr objeto, const std::string& miembro) {
    auto am = std::make_unique<AccesoMiembro>();
    am->objeto = std::move(objeto);
    am->miembro = miembro;
    return am;
}

static ExprPtr llamadaMiembro(ExprPtr objeto, const std::string& miembro,
                               std::vector<ExprPtr> args) {
    auto ll = std::make_unique<Llamada>();
    ll->destino = accesoMiembro(std::move(objeto), miembro);
    for (auto& a : args) ll->argumentos.push_back(std::move(a));
    return ll;
}

static void prueba_l7_builtin_un_argumento(GeneradorLLVM& gen) {
    llvm::Module modulo("l7_builtin_un_argumento", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    std::vector<ExprPtr> args;
    args.push_back(litCadena("hola"));
    llvm::Value* resultado = gen.genExpr(*llamada("escribir", std::move(args)), builder, modulo);
    CHECK(resultado != nullptr, "escribir(...) debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_escribir("), "escribir debe llamar a lat_escribir\n" << ir);
    verificarModulo("l7_builtin_un_argumento", modulo);
}

static void prueba_l7_builtin_argumento_faltante_se_completa_con_nulo(GeneradorLLVM& gen) {
    llvm::Module modulo("l7_builtin_arg_faltante", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* resultado = gen.genExpr(*llamada("imprimir", {}), builder, modulo);
    CHECK(resultado != nullptr, "imprimir() sin argumentos debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_nulo("),
          "el argumento ausente de un builtin debe completarse con lat_nulo()\n" << ir);
    CHECK(contiene(ir, "call void @lat_imprimir("), "imprimir debe llamar a lat_imprimir\n" << ir);
    verificarModulo("l7_builtin_arg_faltante", modulo);
}

static void prueba_l7_builtin_sin_argumentos(GeneradorLLVM& gen) {
    llvm::Module modulo("l7_builtin_sin_argumentos", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* resultado = gen.genExpr(*llamada("leer", {}), builder, modulo);
    CHECK(resultado != nullptr, "leer() debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_leer("), "leer debe llamar a lat_leer sin argumentos\n" << ir);
    verificarModulo("l7_builtin_sin_argumentos", modulo);
}

static void prueba_l7_imprimirf_variadica(GeneradorLLVM& gen) {
    llvm::Module modulo("l7_imprimirf", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    std::vector<ExprPtr> args;
    args.push_back(litCadena("%d\n"));
    args.push_back(litNumero(5));
    llvm::Value* resultado = gen.genExpr(*llamada("imprimirf", std::move(args)), builder, modulo);
    CHECK(resultado == nullptr,
          "imprimirf no tiene celda de retorno (lat_imprimirf es void) -- debe devolver nullptr");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    // Llamada a una función variádica: LLVM imprime el tipo de la llamada
    // ("call void (...) @lat_imprimirf(") en vez de "call void @lat_imprimirf("
    // -- mismo formato que ya usan las comprobaciones de lat_lista_de en las
    // pruebas de la Fase L4/L6, por eso aquí se busca solo el nombre.
    CHECK(contiene(ir, "@lat_imprimirf("), "imprimirf debe llamar a lat_imprimirf\n" << ir);
    verificarModulo("l7_imprimirf", modulo);
}

static void prueba_l7_libreria_llamada_simple(GeneradorLLVM& gen) {
    llvm::Module modulo("l7_libreria_simple", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    std::vector<ExprPtr> args;
    args.push_back(litCadena("hola"));
    llvm::Value* resultado =
        gen.genExpr(*llamadaMiembro(identificador("cadena"), "mayusculas", std::move(args)),
                    builder, modulo);
    CHECK(resultado != nullptr, "cadena.mayusculas(...) debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_cadena_mayusculas("),
          "cadena.mayusculas debe llamar a lat_cadena_mayusculas\n" << ir);
    verificarModulo("l7_libreria_simple", modulo);
}

static void prueba_l7_libreria_sin_argumentos(GeneradorLLVM& gen) {
    llvm::Module modulo("l7_libreria_sin_argumentos", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* resultado =
        gen.genExpr(*llamadaMiembro(identificador("mate"), "pi", {}), builder, modulo);
    CHECK(resultado != nullptr, "mate.pi() debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_mate_pi("), "mate.pi debe llamar a lat_mate_pi\n" << ir);
    verificarModulo("l7_libreria_sin_argumentos", modulo);
}

static void prueba_l7_libreria_cadena_formato_variadica(GeneradorLLVM& gen) {
    llvm::Module modulo("l7_cadena_formato", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    std::vector<ExprPtr> args;
    args.push_back(litCadena("%d-%d"));
    args.push_back(litNumero(1));
    args.push_back(litNumero(2));
    llvm::Value* resultado =
        gen.genExpr(*llamadaMiembro(identificador("cadena"), "formato", std::move(args)), builder,
                    modulo);
    CHECK(resultado != nullptr, "cadena.formato(...) debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "@lat_cadena_formato("),
          "cadena.formato debe llamar a lat_cadena_formato\n" << ir);
    verificarModulo("l7_cadena_formato", modulo);
}

static void prueba_l7_metodo_objeto_dinamico(GeneradorLLVM& gen) {
    llvm::Module modulo("l7_metodo_objeto_dinamico", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* celdaObj = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "v_milib");
    std::unordered_map<std::string, llvm::Value*> variables{{"milib", celdaObj}};

    std::vector<ExprPtr> args;
    args.push_back(litNumero(1));
    args.push_back(litNumero(2));
    llvm::Value* resultado =
        gen.genExpr(*llamadaMiembro(identificador("milib"), "sumarExportada", std::move(args)),
                    builder, modulo, variables);
    CHECK(resultado != nullptr, "milib.sumarExportada(...) debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "@lat_obj_llamar_metodo("),
          "una llamada objeto.metodo(...) que no es de biblioteca ni funcion de usuario debe "
          "usar el despacho dinamico lat_obj_llamar_metodo\n"
              << ir);
    CHECK(contiene(ir, "c\"sumarExportada\\00\""),
          "debe incrustar el nombre del metodo/funcion exportada como literal\n" << ir);
    CHECK(contiene(ir, "i32 2"), "debe pasar el numero de argumentos (2) como i32\n" << ir);
    verificarModulo("l7_metodo_objeto_dinamico", modulo);
}

static void prueba_l7_llamada_a_identificador_no_soportado_devuelve_nulo(GeneradorLLVM& gen) {
    llvm::Module modulo("l7_llamada_no_soportada", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    // Ni builtin ni funcion de usuario ya declarada -- no deberia ocurrir
    // con AST real (el analizador semantico ya rechaza llamar algo que no
    // existe), pero debe devolver nullptr en vez de crashear.
    CHECK(gen.genExpr(*llamada("funcionQueNoExiste", {}), builder, modulo) == nullptr,
          "una llamada a un identificador que no es builtin ni funcion de usuario conocida debe "
          "devolver nullptr");
}

// --- Fase L8: POO ------------------------------------------------------------

static CampoDef campoDef(const std::string& nombre, ExprPtr valorDefecto = nullptr) {
    CampoDef c;
    c.nombre = nombre;
    c.valorDefecto = std::move(valorDefecto);
    return c;
}

static MetodoDef metodoDefBase(const std::string& nombre) {
    MetodoDef m;
    m.nombre = nombre;
    return m;
}

static ExprPtr accesoEste() {
    return std::make_unique<AccesoEste>();
}

static ExprPtr nuevoExpr(const std::string& clase, std::vector<ExprPtr> args) {
    auto n = std::make_unique<NuevoExpr>();
    n->clase = clase;
    for (auto& a : args) n->argumentos.push_back(std::move(a));
    return n;
}

static ExprPtr esExpr(ExprPtr objeto, const std::string& clase) {
    auto e = std::make_unique<EsExpr>();
    e->objeto = std::move(objeto);
    e->clase = clase;
    return e;
}

static SentPtr llamadaBaseSent(std::vector<ExprPtr> args) {
    auto b = std::make_unique<LlamadaBase>();
    for (auto& a : args) b->argumentos.push_back(std::move(a));
    return b;
}

static SentPtr asignacionDestino(ExprPtr destino, ExprPtr valor) {
    auto a = std::make_unique<Asignacion>();
    a->destinos.push_back(std::move(destino));
    a->valores.push_back(std::move(valor));
    return a;
}

static void prueba_l8_nuevo_estructura_simple(GeneradorLLVM& gen) {
    llvm::Module modulo("l8_nuevo_estructura", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    Programa programa;
    auto e = std::make_unique<EstructuraDef>();
    e->nombre = "Punto";
    e->campos.push_back(campoDef("x"));
    e->campos.push_back(campoDef("y"));
    MetodoDef ctor = metodoDefBase("Punto");
    ctor.esConstructor = true;
    ctor.parametros.push_back(ParamFuncion{"x"});
    ctor.parametros.push_back(ParamFuncion{"y"});
    ctor.cuerpo.push_back(asignacionDestino(accesoMiembro(accesoEste(), "x"), identificador("x")));
    ctor.cuerpo.push_back(asignacionDestino(accesoMiembro(accesoEste(), "y"), identificador("y")));
    e->metodos.push_back(std::move(ctor));
    EstructuraDef* ePtr = e.get();
    programa.sentencias.push_back(std::move(e));

    gen.recolectarTipos(programa);
    gen.genEstructura(*ePtr, modulo);  // cuerpo del constructor generado ANTES de nuevo Punto(...).

    std::vector<ExprPtr> args;
    args.push_back(litNumero(3));
    args.push_back(litNumero(4));
    llvm::Value* resultado = gen.genExpr(*nuevoExpr("Punto", std::move(args)), builder, modulo);
    CHECK(resultado != nullptr, "nuevo Punto(...) debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "c\"Punto\\00\""),
          "debe crear el objeto con el nombre de la estructura\n" << ir);
    CHECK(contiene(ir, "call void @lat_obj_nuevo("), "debe llamar a lat_obj_nuevo\n" << ir);
    CHECK(contiene(ir, "call void @lat_fn_Punto_Punto("), "debe invocar al constructor\n" << ir);
    verificarModulo("l8_nuevo_estructura", modulo);
}

static void prueba_l8_nuevo_clase_herencia_cadena_ancestros(GeneradorLLVM& gen) {
    llvm::Module modulo("l8_nuevo_herencia", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    Programa programa;
    auto a = std::make_unique<ClaseDef>();
    a->nombre = "Animal";
    auto b = std::make_unique<ClaseDef>();
    b->nombre = "Perro";
    b->padre = "Animal";
    programa.sentencias.push_back(std::move(a));
    programa.sentencias.push_back(std::move(b));
    gen.recolectarTipos(programa);

    llvm::Value* resultado = gen.genExpr(*nuevoExpr("Perro", {}), builder, modulo);
    CHECK(resultado != nullptr, "nuevo Perro() debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "c\"Animal\\00\""),
          "debe crear el objeto con el ancestro mas antiguo (Animal)\n" << ir);
    CHECK(contiene(ir, "c\"Perro\\00\""),
          "debe registrar tambien la clase hoja (Perro) via lat_obj_set_clase\n" << ir);
    size_t posNuevo = posicionLlamada(ir, "call void @lat_obj_nuevo(");
    size_t posSetClase = posicionLlamada(ir, "call void @lat_obj_set_clase(");
    CHECK(posNuevo != std::string::npos && posSetClase != std::string::npos && posNuevo < posSetClase,
          "lat_obj_nuevo(raiz) debe emitirse antes de lat_obj_set_clase(hoja)\n" << ir);
    verificarModulo("l8_nuevo_herencia", modulo);
}

static void prueba_l8_nuevo_registra_campo_default_y_metodo(GeneradorLLVM& gen) {
    llvm::Module modulo("l8_nuevo_registro", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    Programa programa;
    auto c = std::make_unique<ClaseDef>();
    c->nombre = "Contador";
    c->campos.push_back(campoDef("valor", litNumero(0)));
    MetodoDef m = metodoDefBase("obtener");
    m.cuerpo.push_back(retornar(accesoMiembro(accesoEste(), "valor")));
    c->metodos.push_back(std::move(m));
    ClaseDef* cPtr = c.get();
    programa.sentencias.push_back(std::move(c));

    gen.recolectarTipos(programa);
    gen.genClase(*cPtr, modulo);  // cuerpo de "obtener" generado ANTES de nuevo Contador().

    llvm::Value* resultado = gen.genExpr(*nuevoExpr("Contador", {}), builder, modulo);
    CHECK(resultado != nullptr, "nuevo Contador() debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_obj_set("),
          "debe registrar el campo con valor por defecto\n" << ir);
    CHECK(contiene(ir, "call void @lat_funcion_nueva("),
          "debe envolver el metodo en lat_funcion_nueva\n" << ir);
    CHECK(contiene(ir, "call void @lat_obj_set_metodo("),
          "debe registrar el metodo de instancia\n" << ir);
    CHECK(contiene(ir, "@lat_fn_Contador_obtener"),
          "debe referenciar el puntero a la funcion generada para el metodo\n" << ir);
    verificarModulo("l8_nuevo_registro", modulo);
}

static void prueba_l8_es_expr(GeneradorLLVM& gen) {
    llvm::Module modulo("l8_es_expr", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    llvm::Value* celdaObj = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "v_obj");
    std::unordered_map<std::string, llvm::Value*> variables{{"obj", celdaObj}};

    llvm::Value* resultado =
        gen.genExpr(*esExpr(identificador("obj"), "Animal"), builder, modulo, variables);
    CHECK(resultado != nullptr, "'obj es Animal' debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call i32 @lat_obj_es_instancia("),
          "'es' debe llamar a lat_obj_es_instancia (retorna int, sin sret)\n" << ir);
    CHECK(contiene(ir, "c\"Animal\\00\""), "debe incrustar el nombre de la clase como literal\n" << ir);
    CHECK(contiene(ir, "call void @lat_logico("),
          "el resultado entero debe envolverse con lat_logico\n" << ir);
    verificarModulo("l8_es_expr", modulo);
}

static void prueba_l8_metodo_acceso_este(GeneradorLLVM& gen) {
    llvm::Module modulo("l8_metodo_este", gen.contexto());

    MetodoDef m = metodoDefBase("identidad");
    m.cuerpo.push_back(retornar(accesoEste()));

    gen.genMetodo("Cosa", m, "", modulo);

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "define internal void @lat_fn_Cosa_identidad("),
          "debe definir el metodo con la firma sret/nargs/args\n" << ir);
    CHECK(contiene(ir, "arg_presente:") && contiene(ir, "arg_ausente:"),
          "'este' debe poblarse con una rama real (nargs > 0) ? args[0] : lat_nulo()\n" << ir);
    verificarModulo("l8_metodo_este", modulo);
}

static void prueba_l8_metodo_parametro_opcional(GeneradorLLVM& gen) {
    llvm::Module modulo("l8_metodo_parametro", gen.contexto());

    MetodoDef m = metodoDefBase("saludar");
    m.parametros.push_back(ParamFuncion{"nombre"});
    m.cuerpo.push_back(retornar(identificador("nombre")));

    gen.genMetodo("Persona", m, "", modulo);

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "define internal void @lat_fn_Persona_saludar("), "debe definir el metodo\n" << ir);
    size_t primeraRama = ir.find("hay_arg");
    size_t segundaRama = primeraRama == std::string::npos ? std::string::npos
                                                            : ir.find("hay_arg", primeraRama + 1);
    CHECK(primeraRama != std::string::npos && segundaRama != std::string::npos,
          "debe haber una comprobacion 'hay_arg' para 'este' y otra para el parametro 'nombre'\n" << ir);
    verificarModulo("l8_metodo_parametro", modulo);
}

static void prueba_l8_metodo_estatico_sin_este(GeneradorLLVM& gen) {
    llvm::Module modulo("l8_metodo_estatico_sin_este", gen.contexto());

    MetodoDef m = metodoDefBase("crear");
    m.esEstatico = true;
    m.cuerpo.push_back(retornar(litNumero(1)));

    gen.genMetodo("Fabrica", m, "", modulo);

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "define internal void @lat_fn_Fabrica_crear("), "debe definir el metodo\n" << ir);
    CHECK(!contiene(ir, "hay_arg"),
          "un metodo estatico sin parametros no debe generar ninguna celda de argumento "
          "(ni 'este' ni parametros)\n"
              << ir);
    verificarModulo("l8_metodo_estatico_sin_este", modulo);
}

static void prueba_l8_metodo_abstracto_no_genera_nada(GeneradorLLVM& gen) {
    llvm::Module modulo("l8_metodo_abstracto", gen.contexto());

    MetodoDef m = metodoDefBase("firma");
    m.esAbstracto = true;

    gen.genMetodo("IContrato", m, "", modulo);

    CHECK(modulo.getFunction("lat_fn_IContrato_firma") == nullptr,
          "un metodo abstracto no debe declarar ni definir ninguna funcion");
    verificarModulo("l8_metodo_abstracto", modulo);
}

static void prueba_l8_genMetodo_no_duplica_cuerpo(GeneradorLLVM& gen) {
    llvm::Module modulo("l8_metodo_no_duplica", gen.contexto());

    MetodoDef m = metodoDefBase("una_vez");
    m.cuerpo.push_back(retornar(litNumero(1)));

    gen.genMetodo("X", m, "", modulo);
    gen.genMetodo("X", m, "", modulo);  // segunda llamada: no debe generar un segundo cuerpo.

    std::string ir = irComoTexto(modulo);
    size_t primera = ir.find("define internal void @lat_fn_X_una_vez(");
    CHECK(primera != std::string::npos, "debe existir una definicion de lat_fn_X_una_vez\n" << ir);
    size_t segunda = ir.find("define internal void @lat_fn_X_una_vez(", primera + 1);
    CHECK(segunda == std::string::npos,
          "una segunda llamada a genMetodo no debe duplicar el cuerpo\n" << ir);
    verificarModulo("l8_metodo_no_duplica", modulo);
}

static void prueba_l8_llamada_metodo_estatico(GeneradorLLVM& gen) {
    llvm::Module modulo("l8_llamada_estatico", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    Programa programa;
    auto c = std::make_unique<ClaseDef>();
    c->nombre = "Fabrica";
    MetodoDef m = metodoDefBase("crear");
    m.esEstatico = true;
    m.parametros.push_back(ParamFuncion{"nombre"});
    m.cuerpo.push_back(retornar(identificador("nombre")));
    c->metodos.push_back(std::move(m));
    ClaseDef* cPtr = c.get();
    programa.sentencias.push_back(std::move(c));

    gen.recolectarTipos(programa);
    gen.genClase(*cPtr, modulo);

    std::vector<ExprPtr> args;
    args.push_back(litCadena("Luna"));
    llvm::Value* resultado = gen.genExpr(
        *llamadaMiembro(identificador("Fabrica"), "crear", std::move(args)), builder, modulo);
    CHECK(resultado != nullptr, "Fabrica.crear(...) debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_fn_Fabrica_crear("),
          "un metodo estatico conocido debe resolverse a una llamada directa\n" << ir);
    CHECK(!contiene(ir, "@lat_obj_llamar_metodo("),
          "un metodo estatico conocido no debe caer al despacho dinamico\n" << ir);
    verificarModulo("l8_llamada_estatico", modulo);
}

static void prueba_l8_llamada_metodo_estatico_heredado(GeneradorLLVM& gen) {
    llvm::Module modulo("l8_llamada_estatico_heredado", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    Programa programa;
    auto padre = std::make_unique<ClaseDef>();
    padre->nombre = "Base";
    MetodoDef m = metodoDefBase("version");
    m.esEstatico = true;
    m.cuerpo.push_back(retornar(litNumero(1)));
    padre->metodos.push_back(std::move(m));
    ClaseDef* padrePtr = padre.get();

    auto hijo = std::make_unique<ClaseDef>();
    hijo->nombre = "Derivada";
    hijo->padre = "Base";

    programa.sentencias.push_back(std::move(padre));
    programa.sentencias.push_back(std::move(hijo));
    gen.recolectarTipos(programa);
    gen.genClase(*padrePtr, modulo);

    llvm::Value* resultado =
        gen.genExpr(*llamadaMiembro(identificador("Derivada"), "version", {}), builder, modulo);
    CHECK(resultado != nullptr, "Derivada.version() (heredado de Base) debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_fn_Base_version("),
          "un metodo estatico heredado debe resolverse a la funcion de la clase que lo declara "
          "(Base), nunca reimplementarse en la clase derivada\n"
              << ir);
    CHECK(contiene(ir, "null"),
          "una llamada estatica sin argumentos debe pasar un puntero nulo para 'args'\n" << ir);
    verificarModulo("l8_llamada_estatico_heredado", modulo);
}

static void prueba_l8_llamada_base_con_constructor_padre(GeneradorLLVM& gen) {
    llvm::Module modulo("l8_llamada_base", gen.contexto());

    Programa programa;
    auto padre = std::make_unique<ClaseDef>();
    padre->nombre = "Animal";
    MetodoDef ctorPadre = metodoDefBase("Animal");
    ctorPadre.esConstructor = true;
    ctorPadre.parametros.push_back(ParamFuncion{"nombre"});
    ctorPadre.cuerpo.push_back(
        asignacionDestino(accesoMiembro(accesoEste(), "nombre"), identificador("nombre")));
    padre->metodos.push_back(std::move(ctorPadre));
    ClaseDef* padrePtr = padre.get();
    programa.sentencias.push_back(std::move(padre));

    gen.recolectarTipos(programa);
    gen.genClase(*padrePtr, modulo);  // cuerpo del constructor de Animal generado antes de base(...).

    MetodoDef ctorHijo = metodoDefBase("Perro");
    ctorHijo.esConstructor = true;
    ctorHijo.parametros.push_back(ParamFuncion{"nombre"});
    std::vector<ExprPtr> argsBase;
    argsBase.push_back(identificador("nombre"));
    ctorHijo.cuerpo.push_back(llamadaBaseSent(std::move(argsBase)));
    gen.genMetodo("Perro", ctorHijo, "Animal", modulo);

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call void @lat_fn_Animal_Animal("),
          "base(...) debe llamar al constructor de la clase padre\n" << ir);
    verificarModulo("l8_llamada_base", modulo);
}

static void prueba_l8_llamada_base_sin_constructor_padre(GeneradorLLVM& gen) {
    llvm::Module modulo("l8_llamada_base_sin_ctor", gen.contexto());

    Programa programa;
    auto padre = std::make_unique<ClaseDef>();
    padre->nombre = "Base";  // sin metodos: no tiene constructor.
    programa.sentencias.push_back(std::move(padre));
    gen.recolectarTipos(programa);

    MetodoDef ctorHijo = metodoDefBase("Hijo");
    ctorHijo.esConstructor = true;
    ctorHijo.cuerpo.push_back(llamadaBaseSent({}));
    gen.genMetodo("Hijo", ctorHijo, "Base", modulo);

    std::string ir = irComoTexto(modulo);
    CHECK(!contiene(ir, "@lat_fn_Base_Base("),
          "sin constructor de clase base, base(...) no debe emitir ninguna llamada\n" << ir);
    verificarModulo("l8_llamada_base_sin_ctor", modulo);
}

static void prueba_l8_gen_interfaz_no_emite_nada(GeneradorLLVM& gen) {
    llvm::Module modulo("l8_gen_interfaz", gen.contexto());

    InterfazDef i;
    i.nombre = "IContrato";
    MetodoDef firma = metodoDefBase("hacer");
    firma.esAbstracto = true;
    i.metodos.push_back(std::move(firma));

    gen.genInterfaz(i);  // no-op: no debe crashear ni declarar nada (no toma 'modulo').

    CHECK(modulo.empty(), "genInterfaz no debe declarar ni definir nada -- paridad con GeneradorC");
    verificarModulo("l8_gen_interfaz", modulo);
}

// --- PLAN_FFI.md (F6): llamadas a funciones "externo" -----------------------
//
// A diferencia de las Fases L2-L8 (que ejercitan genExpr/genSentencia con
// AST construido a mano SIN pasar por generar()), acá tampoco se pasa por
// generar() -- alcanza con recolectarExterno(programa) (pública por el mismo
// motivo que recolectarTipos: permitir pruebas aisladas) para poblar
// funcionesExternas_/bibliotecasEnlazar_ antes de pedirle a
// genExpr(Llamada)/genSentencia(InseguroBloque) que traduzcan la llamada --
// mismo patrón que ya usan las pruebas L8 de método estático
// (recolectarTipos + genExpr(Llamada)).

static SentPtr inseguroBloque(ListaSent cuerpo) {
    auto ib = std::make_unique<InseguroBloque>();
    ib->cuerpo = std::move(cuerpo);
    return ib;
}

static std::unique_ptr<ExternoBloque> externoBloque(const std::string& enlazar,
                                                     std::vector<FuncionExterna> funciones) {
    auto ext = std::make_unique<ExternoBloque>();
    ext->enlazar = enlazar;
    ext->funciones = std::move(funciones);
    return ext;
}

static FuncionExterna funcionExterna(const std::string& nombre,
                                     std::vector<std::pair<std::string, TipoFFI>> parametros,
                                     TipoFFI retorno) {
    FuncionExterna fe;
    fe.nombre = nombre;
    for (auto& p : parametros) fe.parametros.push_back(ParamFFI{p.first, p.second, 0});
    fe.tipoRetorno = retorno;
    return fe;
}

static ExprPtr litNulo() {
    return std::make_unique<LitNulo>();
}

static void prueba_ffi_llamada_sin_enlazar(GeneradorLLVM& gen) {
    llvm::Module modulo("ffi_sin_enlazar", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    Programa programa;
    programa.sentencias.push_back(
        externoBloque("", {funcionExterna("abs", {{"n", TipoFFI::Entero32}}, TipoFFI::Entero32)}));
    gen.recolectarExterno(programa);

    std::vector<ExprPtr> args;
    args.push_back(litNumero(-5.0));
    llvm::Value* resultado = gen.genExpr(*llamada("abs", std::move(args)), builder, modulo);
    CHECK(resultado != nullptr, "abs(-5) debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "declare i32 @abs(i32)"),
          "debe declarar el simbolo nativo con su firma C real (sin firma empaquetada)\n" << ir);
    CHECK(contiene(ir, "call void @lat_ffi_verificar_tipo("),
          "debe verificar dinamicamente el tipo del argumento\n" << ir);
    CHECK(contiene(ir, "call i32 @abs("), "debe llamar al simbolo nativo real\n" << ir);
    CHECK(contiene(ir, "call void @lat_numero("),
          "el retorno entero32 debe empaquetarse como numero (double)\n" << ir);
    verificarModulo("ffi_sin_enlazar", modulo);
}

static void prueba_ffi_enlazar_registra_biblioteca(GeneradorLLVM& gen) {
    Programa programa;
    programa.sentencias.push_back(externoBloque(
        "user32",
        {funcionExterna("MessageBoxA",
                        {{"hwnd", TipoFFI::Puntero}, {"texto", TipoFFI::Cadena},
                         {"titulo", TipoFFI::Cadena}, {"tipo", TipoFFI::Entero32}},
                        TipoFFI::Entero32)}));
    gen.recolectarExterno(programa);

    CHECK(gen.bibliotecasEnlazadas().count("user32") == 1,
          "'externo enlazar \"user32\"' debe registrar la biblioteca en bibliotecasEnlazadas()");
}

static void prueba_ffi_puntero_nulo_bifurca_sin_verificar(GeneradorLLVM& gen) {
    llvm::Module modulo("ffi_puntero_nulo", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    Programa programa;
    programa.sentencias.push_back(
        externoBloque("", {funcionExterna("foo", {{"p", TipoFFI::Puntero}}, TipoFFI::Nulo)}));
    gen.recolectarExterno(programa);

    std::vector<ExprPtr> args;
    args.push_back(litNulo());
    llvm::Value* resultado = gen.genExpr(*llamada("foo", std::move(args)), builder, modulo);
    CHECK(resultado != nullptr, "foo(nulo) debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    // Hallazgo de F4/F6 (ver PLAN_FFI.md): el literal "nulo" hacia un
    // parametro "puntero" NUNCA debe llegar a lat_ffi_verificar_tipo (LAT_NULO
    // != LAT_PUNTERO alli aborta el proceso) -- debe bifurcar antes, con
    // basic blocks reales (no un simple select, que evaluaria ambos lados).
    CHECK(contiene(ir, "ffi_ptr_nulo:"), "debe bifurcar hacia un bloque especifico para 'nulo'\n" << ir);
    CHECK(contiene(ir, "ffi_ptr_verificar:"),
          "debe bifurcar hacia el bloque que llama a lat_ffi_verificar_tipo\n" << ir);
    CHECK(contiene(ir, "phi ptr "),
          "debe fusionar el puntero NULL y el verificado con un phi\n" << ir);
    verificarModulo("ffi_puntero_nulo", modulo);
}

static void prueba_ffi_puntero_no_nulo_encadenado(GeneradorLLVM& gen) {
    llvm::Module modulo("ffi_puntero_no_nulo", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    Programa programa;
    programa.sentencias.push_back(externoBloque(
        "", {funcionExterna("malloc", {{"tam", TipoFFI::Entero64}}, TipoFFI::Puntero),
             funcionExterna("free", {{"p", TipoFFI::Puntero}}, TipoFFI::Nulo)}));
    gen.recolectarExterno(programa);

    // p = malloc(16) -- ejercita el empaquetado de un retorno "puntero".
    llvm::Value* celdaP = builder.CreateAlloca(gen.abi().tipoLatValor(), nullptr, "v_p");
    std::vector<ExprPtr> argsMalloc;
    argsMalloc.push_back(litNumero(16.0));
    llvm::Value* resultadoMalloc = gen.genExpr(*llamada("malloc", std::move(argsMalloc)), builder, modulo);
    CHECK(resultadoMalloc != nullptr, "malloc(16) debe generar un valor");
    builder.CreateStore(builder.CreateLoad(gen.abi().tipoLatValor(), resultadoMalloc), celdaP);

    // free(p) -- ejercita la rama "no nulo" (verificar + leer .como.puntero)
    // de un argumento "puntero" que no es el literal "nulo".
    std::unordered_map<std::string, llvm::Value*> variables{{"p", celdaP}};
    std::vector<ExprPtr> argsFree;
    argsFree.push_back(identificador("p"));
    llvm::Value* resultadoFree =
        gen.genExpr(*llamada("free", std::move(argsFree)), builder, modulo, variables);
    CHECK(resultadoFree != nullptr, "free(p) debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "declare ptr @malloc(i64)"), "malloc debe declararse con su firma C real\n" << ir);
    CHECK(contiene(ir, "declare void @free(ptr)"), "free debe declararse con su firma C real\n" << ir);
    CHECK(contiene(ir, "call void @lat_puntero("),
          "el retorno puntero de malloc debe empaquetarse con lat_puntero\n" << ir);
    CHECK(contiene(ir, "ffi_ptr_verificar:"),
          "un puntero que no es el literal 'nulo' debe pasar por la rama de verificacion\n" << ir);
    verificarModulo("ffi_puntero_no_nulo", modulo);
}

static void prueba_ffi_cadena_y_entero64(GeneradorLLVM& gen) {
    llvm::Module modulo("ffi_cadena_entero64", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    Programa programa;
    programa.sentencias.push_back(
        externoBloque("", {funcionExterna("strlen", {{"s", TipoFFI::Cadena}}, TipoFFI::Entero64)}));
    gen.recolectarExterno(programa);

    std::vector<ExprPtr> args;
    args.push_back(litCadena("hola"));
    llvm::Value* resultado = gen.genExpr(*llamada("strlen", std::move(args)), builder, modulo);
    CHECK(resultado != nullptr, "strlen(\"hola\") debe generar un valor");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "declare i64 @strlen(ptr)"), "strlen debe declararse con su firma C real\n" << ir);
    CHECK(contiene(ir, "call i64 @strlen("), "debe llamar al simbolo nativo real\n" << ir);
    CHECK(contiene(ir, "sitofp i64") || contiene(ir, "uitofp i64"),
          "el retorno entero64 debe convertirse a double antes de empaquetar con lat_numero\n" << ir);
    verificarModulo("ffi_cadena_entero64", modulo);
}

static void prueba_ffi_inseguro_bloque_traduce_cuerpo_tal_cual(GeneradorLLVM& gen) {
    llvm::Module modulo("ffi_inseguro_bloque", gen.contexto());
    llvm::IRBuilder<> builder(gen.contexto());
    prepararFuncionDePrueba(gen.contexto(), modulo, builder, "f");

    Programa programa;
    programa.sentencias.push_back(
        externoBloque("", {funcionExterna("abs", {{"n", TipoFFI::Entero32}}, TipoFFI::Entero32)}));
    gen.recolectarExterno(programa);

    std::vector<ExprPtr> args;
    args.push_back(litNumero(-5.0));
    ListaSent cuerpo;
    cuerpo.push_back(exprSentencia(llamada("abs", std::move(args))));
    gen.genSentencia(*inseguroBloque(std::move(cuerpo)), builder, modulo, {});
    CHECK(builder.GetInsertBlock()->getTerminator() == nullptr,
          "InseguroBloque no debe emitir ningun terminador/basic block propio");
    builder.CreateRetVoid();

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "call i32 @abs("),
          "el cuerpo de 'inseguro' debe traducirse tal cual, sin ningun envoltorio\n" << ir);
    verificarModulo("ffi_inseguro_bloque", modulo);
}

// --- Hallazgo real (auditoría de input/): variables de nivel superior ------
//
// Una variable/constante de nivel superior (p.ej. "const PI = 3.14159") se
// declaraba como un `alloca` local al entry block de `main`, invisible para
// cualquier función definida a nivel superior que la referenciara --
// `genExpr(Identificador)` devolvía `nullptr` porque el nombre no estaba en
// el `variables` local de esa función. `declararGlobales()` (pública por el
// mismo motivo que `recolectarTipos`) las declara como
// `llvm::GlobalVariable` reales del módulo; `genFuncion`/`genMetodo` las
// fusionan en su propio `variables` local.

static void prueba_global_visible_en_funcion(GeneradorLLVM& gen) {
    llvm::Module modulo("global_visible_en_funcion", gen.contexto());

    Programa programa;
    programa.sentencias.push_back(asignacionSimple("PI", litNumero(3.14159)));
    gen.declararGlobales(programa, modulo);

    FuncionDef f;
    f.nombre = "area_circulo";
    f.parametros.push_back(ParamFuncion{"radio"});
    f.cuerpo.push_back(retornar(
        binaria("*", binaria("*", identificador("PI"), identificador("radio")), identificador("radio"))));
    gen.genFuncion(f, modulo);

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "@v_PI = internal global %struct.LatValor zeroinitializer"),
          "PI debe declararse como global real del modulo, no alloca local\n" << ir);
    CHECK(contiene(ir, "@v_PI"),
          "la funcion debe poder referenciar la celda global por nombre\n" << ir);
    verificarModulo("global_visible_en_funcion", modulo);
}

static void prueba_local_con_mismo_nombre_que_global_no_colisiona(GeneradorLLVM& gen) {
    llvm::Module modulo("local_shadow_global", gen.contexto());

    Programa programa;
    programa.sentencias.push_back(asignacionSimple("x", litNumero(1.0)));
    gen.declararGlobales(programa, modulo);

    FuncionDef f;
    f.nombre = "usa_local_no_la_global";
    f.cuerpo.push_back(asignacionSimple("x", litNumero(99.0)));  // local: no debe mutar la global
    f.cuerpo.push_back(retornar(identificador("x")));
    gen.genFuncion(f, modulo);

    std::string ir = irComoTexto(modulo);
    CHECK(contiene(ir, "%v_x = alloca %struct.LatValor"),
          "un local con el mismo nombre que una global debe declarar su "
          "propio alloca, no reusar la celda global\n" << ir);
    verificarModulo("local_shadow_global", modulo);
}

// "global": a diferencia de la prueba anterior (variable de nivel superior
// SIN la palabra clave, que se sombrea), una asignación dentro del cuerpo a
// un nombre declarado "global" (Asignacion::esGlobal) NO debe declarar
// ningún alloca local -- debe mutar la GlobalVariable real (ver el
// comentario de globalesExplicitos_ en compiler_llvm.h y
// declararGlobales()/genFuncion en compiler_llvm.cpp).
static void prueba_global_mutable_no_crea_alloca_local(GeneradorLLVM& gen) {
    llvm::Module modulo("global_mutable_no_crea_alloca", gen.contexto());

    Programa programa;
    auto declaracion = asignacionSimple("contador", litNumero(0.0));
    static_cast<Asignacion*>(declaracion.get())->esGlobal = true;
    programa.sentencias.push_back(std::move(declaracion));
    gen.declararGlobales(programa, modulo);

    FuncionDef f;
    f.nombre = "incrementar";
    f.cuerpo.push_back(asignacionSimple(
        "contador", binaria("+", identificador("contador"), litNumero(1.0))));
    gen.genFuncion(f, modulo);

    std::string ir = irComoTexto(modulo);
    CHECK(!contiene(ir, "%v_contador = alloca"),
          "una variable 'global' no debe declarar ningun alloca local dentro "
          "de la funcion que la muta\n" << ir);
    CHECK(contiene(ir, "store %struct.LatValor %") && contiene(ir, "@v_contador"),
          "la asignacion dentro de la funcion debe escribir la celda global "
          "real (@v_contador)\n" << ir);
    verificarModulo("global_mutable_no_crea_alloca", modulo);
}

static void prueba_funcion_anonima_se_genera_y_se_invoca() {
    GeneradorLLVM gen;
    Programa programa;

    auto anonima = std::make_unique<FuncionAnonima>();
    anonima->parametros.push_back(ParamFuncion{"x"});
    anonima->cuerpo.push_back(retornar(binaria("+", identificador("x"), litNumero(1))));
    programa.sentencias.push_back(asignacionSimple("f", std::move(anonima)));
    std::vector<ExprPtr> argumentos;
    argumentos.push_back(litNumero(41));
    programa.sentencias.push_back(exprSentencia(llamada("f", std::move(argumentos))));

    std::unique_ptr<llvm::Module> modulo = gen.generar(programa);
    CHECK(modulo != nullptr, "el programa con una función anónima debe generar un módulo válido");
    if (!modulo) return;

    std::string ir = irComoTexto(*modulo);
    CHECK(contiene(ir, "define internal void @lat_fn_anon_0("),
          "la función anónima debe generarse con linkage interno\n" << ir);
    CHECK(contiene(ir, "call void @lat_funcion_nueva_llvm("),
          "la función anónima debe empaquetarse como un valor función LLVM\n" << ir);
    CHECK(contiene(ir, "call void @lat_llamar_funcion_llvm_args("),
          "el valor función debe invocarse mediante la entrada de runtime con ABI LLVM\n" << ir);
    verificarModulo("funcion_anonima_se_genera_y_se_invoca", *modulo);
}

// --- PLAN_REPL.md R3: codegen LLVM de celdas --------------------------------

static size_t contarLineasCon(const std::string& ir, const std::string& a,
                              const std::string& b) {
    size_t n = 0;
    std::istringstream flujo(ir);
    std::string linea;
    while (std::getline(flujo, linea))
        if (linea.find(a) != std::string::npos && linea.find(b) != std::string::npos)
            ++n;
    return n;
}

static GeneradorLLVM::OpcionesGeneracionRepl opcionesCeldaRepl(int indice, size_t inicio,
                                                               bool primeraCelda,
                                                               bool capturarResultado) {
    GeneradorLLVM::OpcionesGeneracionRepl opciones;
    const std::string sufijo = std::to_string(indice);
    opciones.prefijoSimbolos = "__latino_celda_" + sufijo + "_";
    opciones.nombreFuncionCelda = "__latino_celda_" + sufijo;
    opciones.inicioSentenciasCelda = inicio;
    opciones.primeraCelda = primeraCelda;
    opciones.capturarResultado = capturarResultado;
    return opciones;
}

// Celda 0: variables nuevas con linkage externo, sin main, inicialización del
// runtime una sola vez y eco de la última expresión.
static void prueba_r3_primera_celda() {
    GeneradorLLVM gen;
    Programa programa;
    programa.sentencias.push_back(asignacionSimple("x", litNumero(42)));
    programa.sentencias.push_back(exprSentencia(identificador("x")));

    std::unique_ptr<llvm::Module> modulo =
        gen.generarCelda(programa, opcionesCeldaRepl(0, 0, /*primeraCelda=*/true,
                                                     /*capturarResultado=*/true));
    CHECK(modulo != nullptr, "R3: la primera celda debe generar un modulo valido");
    if (!modulo) return;
    std::string ir = irComoTexto(*modulo);

    CHECK(contiene(ir, "define void @__latino_celda_0("),
          "R3: debe definirse la funcion void de la celda\n" << ir);
    CHECK(!contiene(ir, "define i32 @main("), "R3: una celda no debe definir main\n" << ir);
    CHECK(contiene(ir, "@v_x = global %struct.LatValor zeroinitializer"),
          "R3: una variable nueva se define en este modulo con linkage externo\n" << ir);
    CHECK(contiene(ir, "@__repl_resultado = global %struct.LatValor zeroinitializer"),
          "R3: la primera celda define __repl_resultado\n" << ir);
    CHECK(contiene(ir, "call void @lat_set_args("),
          "R3: la primera celda inicializa los argumentos del runtime\n" << ir);
    CHECK(contiene(ir, "call void @lat_abi_verificar("),
          "R3: la primera celda verifica el ABI\n" << ir);

    // Prologo (nulo) + eco de la unica ExprSentencia.
    CHECK(contarLineasCon(ir, "store %struct.LatValor", "@__repl_resultado") == 2,
          "R3: el prologo escribe nulo y la ultima expresion guarda el eco\n" << ir);
    verificarModulo("r3_primera_celda", *modulo);
}

// Celda posterior: las globales/funciones de celdas anteriores se DECLARAN
// externas (el JIT las resuelve); solo se define lo nuevo y no se repite la
// inicialización del runtime.
static void prueba_r3_celda_incremental_declara_externos() {
    GeneradorLLVM gen;
    Programa programa;
    programa.sentencias.push_back(asignacionSimple("x", litNumero(42)));

    auto funcion = std::make_unique<FuncionDef>();
    funcion->nombre = "uno";
    funcion->cuerpo.push_back(retornar(litNumero(7)));
    programa.sentencias.push_back(std::move(funcion));

    // Sentencias de la celda 2: solo una llamada a la funcion de la celda 1.
    std::vector<ExprPtr> sinArgumentos;
    programa.sentencias.push_back(exprSentencia(llamada("uno", std::move(sinArgumentos))));

    GeneradorLLVM::OpcionesGeneracionRepl opciones =
        opcionesCeldaRepl(2, /*inicio=*/2, /*primeraCelda=*/false,
                          /*capturarResultado=*/true);
    opciones.variablesDefinidas = {"x"};
    opciones.funcionesDefinidas = {"uno"};

    std::unique_ptr<llvm::Module> modulo = gen.generarCelda(programa, opciones);
    CHECK(modulo != nullptr, "R3: una celda incremental debe generar un modulo valido");
    if (!modulo) return;
    std::string ir = irComoTexto(*modulo);

    CHECK(contiene(ir, "define void @__latino_celda_2("),
          "R3: debe definirse la funcion de la celda 2\n" << ir);
    CHECK(contiene(ir, "declare void @lat_fn_uno("),
          "R3: una funcion de una celda anterior se declara externa\n" << ir);
    CHECK(!contiene(ir, "define void @lat_fn_uno("),
          "R3: una funcion de una celda anterior no se vuelve a definir\n" << ir);
    CHECK(contiene(ir, "call void @lat_fn_uno("),
          "R3: la celda puede llamar a la funcion ya materializada\n" << ir);
    CHECK(contiene(ir, "@v_x = external global %struct.LatValor"),
          "R3: una variable de una celda anterior se declara externa\n" << ir);
    CHECK(contiene(ir, "@__repl_resultado = external global %struct.LatValor"),
          "R3: __repl_resultado solo se define en la primera celda\n" << ir);
    CHECK(!contiene(ir, "call void @lat_set_args("),
          "R3: solo la primera celda inicializa los argumentos\n" << ir);
    CHECK(!contiene(ir, "call void @lat_abi_verificar("),
          "R3: solo la primera celda verifica el ABI\n" << ir);
    verificarModulo("r3_celda_incremental", *modulo);
}

// Una celda que solo define una funcion no ejecuta su cuerpo: la funcion se
// define, pero la funcion de la celda nunca la llama.
static void prueba_r3_definir_funcion_no_ejecuta_cuerpo() {
    GeneradorLLVM gen;
    Programa programa;
    auto funcion = std::make_unique<FuncionDef>();
    funcion->nombre = "uno";
    funcion->cuerpo.push_back(retornar(litNumero(7)));
    programa.sentencias.push_back(std::move(funcion));

    std::unique_ptr<llvm::Module> modulo =
        gen.generarCelda(programa, opcionesCeldaRepl(0, 0, /*primeraCelda=*/true,
                                                     /*capturarResultado=*/false));
    CHECK(modulo != nullptr, "R3: una celda con solo definiciones debe ser valida");
    if (!modulo) return;
    std::string ir = irComoTexto(*modulo);

    CHECK(contiene(ir, "define void @lat_fn_uno("),
          "R3: la funcion definida en la celda debe generarse\n" << ir);
    CHECK(!contiene(ir, "call void @lat_fn_uno("),
          "R3: definir una funcion no ejecuta su cuerpo\n" << ir);
    verificarModulo("r3_definir_funcion_no_ejecuta", *modulo);
}

// El eco se emite SOLO para la ultima ExprSentencia de la celda; ans tambien
// se actualiza en ese caso (D7).
static void prueba_r3_eco_solo_ultima_expresion() {
    GeneradorLLVM gen;
    Programa programa;
    // Preludio de sesion (nunca se ejecuta: inicio = 1).
    programa.sentencias.push_back(asignacionSimple("ans", litNulo()));
    programa.sentencias.push_back(asignacionSimple("x", litNumero(1)));
    programa.sentencias.push_back(exprSentencia(identificador("x")));
    programa.sentencias.push_back(exprSentencia(identificador("x")));

    std::unique_ptr<llvm::Module> modulo =
        gen.generarCelda(programa, opcionesCeldaRepl(0, /*inicio=*/1,
                                                     /*primeraCelda=*/true,
                                                     /*capturarResultado=*/true));
    CHECK(modulo != nullptr, "R3: la celda con dos expresiones debe ser valida");
    if (!modulo) return;
    std::string ir = irComoTexto(*modulo);

    CHECK(contarLineasCon(ir, "store %struct.LatValor", "@__repl_resultado") == 2,
          "R3: solo la ultima ExprSentencia guarda el eco (mas el prologo)\n" << ir);
    CHECK(contarLineasCon(ir, "store %struct.LatValor", "@v_ans") == 1,
          "R3: ans se actualiza exactamente una vez (ultima expresion)\n" << ir);
    verificarModulo("r3_eco_ultima_expresion", *modulo);
}

// Los simbolos internos de la celda (funciones anonimas) llevan el prefijo de
// la sesion, para que dos celdas no colisionen en el JITDylib compartido.
static void prueba_r3_anonimas_prefijadas_por_celda() {
    GeneradorLLVM gen;
    Programa programa;

    auto anonima0 = std::make_unique<FuncionAnonima>();
    anonima0->parametros.push_back(ParamFuncion{"x"});
    anonima0->cuerpo.push_back(retornar(identificador("x")));
    programa.sentencias.push_back(asignacionSimple("f", std::move(anonima0)));

    std::unique_ptr<llvm::Module> modulo0 =
        gen.generarCelda(programa, opcionesCeldaRepl(0, 0, /*primeraCelda=*/true,
                                                     /*capturarResultado=*/false));
    CHECK(modulo0 != nullptr, "R3: la celda 0 con funcion anonima debe ser valida");
    if (modulo0) {
        std::string ir0 = irComoTexto(*modulo0);
        CHECK(contiene(ir0, "define internal void @__latino_celda_0_lat_fn_anon_0("),
              "R3: la funcion anonima lleva el prefijo de la celda 0\n" << ir0);
        verificarModulo("r3_anonima_celda_0", *modulo0);
    }

    auto anonima1 = std::make_unique<FuncionAnonima>();
    anonima1->cuerpo.push_back(retornar(litNumero(1)));
    programa.sentencias.push_back(asignacionSimple("g", std::move(anonima1)));

    GeneradorLLVM::OpcionesGeneracionRepl opciones =
        opcionesCeldaRepl(1, /*inicio=*/1, /*primeraCelda=*/false,
                          /*capturarResultado=*/false);
    opciones.variablesDefinidas = {"f"};

    std::unique_ptr<llvm::Module> modulo1 = gen.generarCelda(programa, opciones);
    CHECK(modulo1 != nullptr, "R3: la celda 1 con otra funcion anonima debe ser valida");
    if (!modulo1) return;
    std::string ir1 = irComoTexto(*modulo1);

    CHECK(contiene(ir1, "define internal void @__latino_celda_1_lat_fn_anon_0("),
          "R3: la funcion anonima lleva el prefijo de la celda 1\n" << ir1);
    CHECK(!contiene(ir1, "define internal void @lat_fn_anon_0("),
          "R3: no debe generarse el nombre sin prefijo (colision entre celdas)\n" << ir1);
    CHECK(!contiene(ir1, "__latino_celda_0_"),
          "R3: la celda 1 no vuelve a generar los simbolos internos de la celda 0\n" << ir1);
    verificarModulo("r3_anonima_celda_1", *modulo1);
}

static void prueba_argumentos_opcionales_y_defecto() {
    // Cada bloque usa un generador propio: las pruebas directas comparten
    // contexto con módulos ya destruidos si se reutiliza el mismo objeto.

    // Una función nombrada recibe los defaults completados en el callsite.
    {
        GeneradorLLVM gen;
        llvm::Module modulo("defecto_llamada_nombrada", gen.contexto());
        FuncionDef f;
        f.nombre = "con_defecto";
        f.parametros.push_back(ParamFuncion{"a"});
        ParamFuncion b{"b"};
        b.valorDefecto = litNumero(7);
        f.parametros.push_back(b);
        f.cuerpo.push_back(retornar(identificador("a")));
        gen.genFuncion(f, modulo);

        llvm::IRBuilder<> builder(gen.contexto());
        prepararFuncionDePrueba(gen.contexto(), modulo, builder, "llamador");
        std::vector<ExprPtr> args;
        args.push_back(litNumero(1));
        CHECK(gen.genExpr(*llamada("con_defecto", std::move(args)), builder, modulo) != nullptr,
              "la llamada con un argumento ausente debe generar un valor\n");
        builder.CreateRetVoid();

        std::string ir = irComoTexto(modulo);
        CHECK(contiene(ir, "7.000000e+00"),
              "el default de la función nombrada se emite en el sitio de llamada\n" << ir);
        CHECK(contiene(ir, "call void @lat_fn_con_defecto("),
              "debe llamarse la función de usuario\n" << ir);
        verificarModulo("defecto_llamada_nombrada", modulo);
    }

    // Una anónima completando sus defaults dentro del callee (nargs/args).
    // Se genera vía `generar()` para que se registre su índice interno, igual
    // que en un programa real.
    {
        GeneradorLLVM gen;
        Programa programa;
        auto anon = std::make_unique<FuncionAnonima>();
        ParamFuncion x{"x"};
        x.valorDefecto = litNumero(10);
        anon->parametros.push_back(x);
        anon->cuerpo.push_back(retornar(identificador("x")));
        programa.sentencias.push_back(asignacionSimple("f", std::move(anon)));

        std::unique_ptr<llvm::Module> modulo = gen.generar(programa);
        CHECK(modulo != nullptr, "el programa con una anónima debe generar un módulo");
        if (!modulo) return;

        std::string ir = irComoTexto(*modulo);
        CHECK(contiene(ir, "anon_defecto_ausente"),
              "la anónima debe tener un bloque para el argumento ausente\n" << ir);
        CHECK(contiene(ir, "1.000000e+01"),
              "el default de la anónima se evalúa dentro del callee\n" << ir);
        verificarModulo("defecto_anonima", *modulo);
    }

    // El despacho dinámico usa el default del método concreto, dentro del
    // propio método (no se interpola en el llamador).
    {
        GeneradorLLVM gen;
        llvm::Module modulo("defecto_metodo", gen.contexto());
        MetodoDef m = metodoDefBase("suma");
        ParamFuncion b{"b"};
        b.valorDefecto = litNumero(3);
        m.parametros.push_back(b);
        m.cuerpo.push_back(retornar(identificador("b")));
        gen.genMetodo("C", m, "", modulo);

        std::string ir = irComoTexto(modulo);
        CHECK(contiene(ir, "defecto_ausente"),
              "el método debe completar el argumento ausente en su cuerpo\n" << ir);
        CHECK(contiene(ir, "3.000000e+00"),
              "el default del método se emite dentro del callee\n" << ir);
        verificarModulo("defecto_metodo", modulo);
    }
}

int main() {
    CHECK(std::string(LATINO_RUNTIME_ABI_LL) != "",
          "config.h debe traer una ruta a runtime_abi.ll cuando LATINO_LLVM_BACKEND esta ON");

    prueba_l2_abi_layout_coincide_con_cxx();
    prueba_l2_declarar_y_llamar_runtime();

    GeneradorLLVM gen;
    prueba_l3_lit_numero(gen);
    prueba_l3_lit_cadena(gen);
    prueba_l3_lit_logico(gen);
    prueba_l3_lit_nulo(gen);
    prueba_l3_identificador(gen);

    prueba_l4_binaria(gen);
    prueba_l4_binaria_op_desconocido(gen);
    prueba_l4_unaria(gen);
    prueba_l4_post_operador(gen);
    prueba_l4_ternaria(gen);
    prueba_l4_acceso_indice(gen);
    prueba_l4_acceso_miembro(gen);
    prueba_l4_lista_literal(gen);
    prueba_l4_lista_literal_resto(gen);
    prueba_l4_dic_literal(gen);
    prueba_l4_declarar_locales(gen);
    prueba_l4_asignacion_simple(gen);
    prueba_l4_asignacion_tipada(gen);
    prueba_l4_asignacion_multiple(gen);

    prueba_l5_si_sino(gen);
    prueba_l5_si_osi(gen);
    prueba_l5_elegir(gen);
    prueba_l5_mientras(gen);
    prueba_l5_mientras_romper(gen);
    prueba_l5_desde(gen);
    prueba_l5_desde_romper(gen);
    prueba_l5_para_rango_y_romper(gen);
    prueba_l5_repetir(gen);
    prueba_l5_romper_sin_bucle_no_crashea(gen);
    prueba_l5_si_anidado_en_mientras(gen);

    prueba_l6_funcion_simple_con_retorno(gen);
    prueba_l6_retornar_sin_valor(gen);
    prueba_l6_retornar_implicito_al_final(gen);
    prueba_l6_llamada_argumentos_faltantes_se_completan_con_nulo(gen);
    prueba_l6_llamada_funcion_variadica(gen);
    prueba_l6_recursion_directa(gen);
    prueba_l6_genFuncion_no_duplica_cuerpo(gen);
    prueba_l6_retornar_sin_funcion_no_crashea(gen);

    prueba_l7_builtin_un_argumento(gen);
    prueba_l7_builtin_argumento_faltante_se_completa_con_nulo(gen);
    prueba_l7_builtin_sin_argumentos(gen);
    prueba_l7_imprimirf_variadica(gen);
    prueba_l7_libreria_llamada_simple(gen);
    prueba_l7_libreria_sin_argumentos(gen);
    prueba_l7_libreria_cadena_formato_variadica(gen);
    prueba_l7_metodo_objeto_dinamico(gen);
    prueba_l7_llamada_a_identificador_no_soportado_devuelve_nulo(gen);

    prueba_l8_nuevo_estructura_simple(gen);
    prueba_l8_nuevo_clase_herencia_cadena_ancestros(gen);
    prueba_l8_nuevo_registra_campo_default_y_metodo(gen);
    prueba_l8_es_expr(gen);
    prueba_l8_metodo_acceso_este(gen);
    prueba_l8_metodo_parametro_opcional(gen);
    prueba_l8_metodo_estatico_sin_este(gen);
    prueba_l8_metodo_abstracto_no_genera_nada(gen);
    prueba_l8_genMetodo_no_duplica_cuerpo(gen);
    prueba_l8_llamada_metodo_estatico(gen);
    prueba_l8_llamada_metodo_estatico_heredado(gen);
    prueba_l8_llamada_base_con_constructor_padre(gen);
    prueba_l8_llamada_base_sin_constructor_padre(gen);
    prueba_l8_gen_interfaz_no_emite_nada(gen);

    prueba_ffi_llamada_sin_enlazar(gen);
    prueba_ffi_enlazar_registra_biblioteca(gen);
    prueba_ffi_puntero_nulo_bifurca_sin_verificar(gen);
    prueba_ffi_puntero_no_nulo_encadenado(gen);
    prueba_ffi_cadena_y_entero64(gen);
    prueba_ffi_inseguro_bloque_traduce_cuerpo_tal_cual(gen);

    prueba_global_visible_en_funcion(gen);
    prueba_local_con_mismo_nombre_que_global_no_colisiona(gen);
    prueba_global_mutable_no_crea_alloca_local(gen);
    prueba_funcion_anonima_se_genera_y_se_invoca();
    prueba_argumentos_opcionales_y_defecto();

    prueba_r3_primera_celda();
    prueba_r3_celda_incremental_declara_externos();
    prueba_r3_definir_funcion_no_ejecuta_cuerpo();
    prueba_r3_eco_solo_ultima_expresion();
    prueba_r3_anonimas_prefijadas_por_celda();

    std::cout << "\nComprobaciones: " << g_checks << "   Fallos: " << g_fallos << std::endl;
    if (g_fallos == 0)
        std::cout << "TODAS LAS PRUEBAS DE CODEGEN LLVM (FASES L2-L8, PLAN_FFI.md F6, PLAN_REPL.md R3) PASARON."
                  << std::endl;
    return g_fallos == 0 ? 0 : 1;
}
