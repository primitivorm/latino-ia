// sesion_repl.cpp — ver sesion_repl.h y input/PLAN_REPL.md (R4).
//
// Orquesta una celda:
//   parsear (parseParaRepl) -> módulos -> incluir -> macros -> agregar al AST
//   acumulado -> análisis semántico del AST completo -> generarCelda ->
//   agregar el módulo al LLJIT -> ejecutar bajo la barrera del runtime.

#include "sesion_repl.h"

#include <cerrno>
#include <csetjmp>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <utility>

#include "analizador_semantico.h"
#include "compiler_llvm.h"
#include "driver_compilacion.h"
#include "lexer.h"
#include "parser.h"
#include "recolector_variables.h"
#include "resolutor_modulos.h"
#include "sesion_jit.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

extern "C" {
#include "latino.h"
}

namespace fs = std::filesystem;

namespace {

using FnCelda = void (*)();

struct ContextoCelda {
    FnCelda funcion;
    void* fibraHost;
};

#ifdef _WIN32
void ejecutarCeldaFibra(void* argumento) {
    ContextoCelda* contexto = static_cast<ContextoCelda*>(argumento);
    contexto->funcion();
    lat_repl_salir();
    SwitchToFiber(contexto->fibraHost);
}
#endif

// Nombre del pseudo-archivo que representa la celda ante ResolutorModulos.
// Solo se usa para resolver `importar` relativo al cwd y para el mensaje de
// ciclos; las declaraciones de la celda no se manglan (ver D9).
fs::path rutaPseudoCelda() { return fs::current_path() / "__latino_repl__.lat"; }

std::string diagnosticoSintaxis(const std::string& mensaje, int linea) {
    std::string texto = "Error de sintaxis";
    if (linea > 0) texto += " en línea " + std::to_string(linea);
    if (!mensaje.empty()) texto += ": " + mensaje;
    return texto;
}

}  // namespace

SesionRepl::SesionRepl(std::ostream& salida, std::ostream& errores)
    : salida_(salida), errores_(errores) {
    jit_ = SesionJit::crear(&errorInicial_);
    if (!jit_) return;

#ifdef _WIN32
    if (IsThreadAFiber()) {
        fibraHost_ = GetCurrentFiber();
    } else {
        fibraHost_ = ConvertThreadToFiber(nullptr);
        fibraPropia_ = fibraHost_ != nullptr;
    }
    if (!fibraHost_) {
        errorInicial_ = "no se pudo convertir el hilo principal en fibra";
        jit_.reset();
        return;
    }
#endif

    crearPreludio();
    // Marco de raíces de la sesión. Queda como el marco más externo del hilo
    // principal; el código generado empuja/saca los suyos por encima.
    lat_raices_empujar(nullptr, 0);
    actualizarRaices();
}

SesionRepl::~SesionRepl() {
    // Las celdas dejan la pila equilibrada; el tope vuelve a ser el marco de
    // la sesión. Si el JIT no se pudo crear nunca se empujó nada.
    if (jit_) {
        lat_raices_sacar();
        jit_.reset();
        jitsJubilados_.clear();
    }
#ifdef _WIN32
    lat_repl_instalar_fibra(nullptr);
    if (fibraPropia_) ConvertFiberToThread();
#endif
}

void SesionRepl::crearPreludio() {
    // D4: `ans = nulo` como primera sentencia del AST acumulado; el
    // analizador la ve declarada y recolectarVariables la incluye. Nunca se
    // ejecuta: su GlobalVariable se cero-inicializa (LAT_NULO == 0).
    auto asignacion = std::make_unique<Asignacion>();
    auto destino = std::make_unique<Identificador>();
    destino->nombre = "ans";
    asignacion->destinos.push_back(std::move(destino));
    asignacion->valores.push_back(std::make_unique<LitNulo>());
    acumulado_.sentencias.push_back(std::move(asignacion));
}

void SesionRepl::recolectarSimbolos(Simbolos* destino) const {
    *destino = Simbolos{};
    recolectarVariables(acumulado_.sentencias, destino->variables, {});
    for (auto& s : acumulado_.sentencias) {
        if (auto* f = dynamic_cast<FuncionDef*>(s.get())) {
            destino->funciones.insert(f->nombre);
        } else if (auto* c = dynamic_cast<ClaseDef*>(s.get())) {
            destino->tipos.insert(c->nombre);
            for (auto& m : c->metodos)
                destino->metodos.insert(c->nombre + "." + m.nombre);
        } else if (auto* e = dynamic_cast<EstructuraDef*>(s.get())) {
            destino->tipos.insert(e->nombre);
            for (auto& m : e->metodos)
                destino->metodos.insert(e->nombre + "." + m.nombre);
        } else if (auto* i = dynamic_cast<InterfazDef*>(s.get())) {
            destino->tipos.insert(i->nombre);
        } else if (auto* e = dynamic_cast<EnumDef*>(s.get())) {
            destino->enums.insert(e->nombre);
        }
    }
}

void SesionRepl::actualizarRaices() {
    // El arreglo no puede mutarse mientras está registrado: se retira el
    // marco, se reconstruye y se vuelve a empujar.
    lat_raices_sacar();
    celdasGlobales_.clear();
    if (jit_) {
        Simbolos actuales;
        recolectarSimbolos(&actuales);
        for (const std::string& nombre : actuales.variables) {
            if (void* direccion = jit_->buscar("v_" + nombre, nullptr))
                celdasGlobales_.push_back(reinterpret_cast<LatValor*>(direccion));
        }
        if (void* direccion = jit_->buscar("__repl_resultado", nullptr))
            celdasGlobales_.push_back(reinterpret_cast<LatValor*>(direccion));
    }
    lat_raices_empujar(celdasGlobales_.data(), celdasGlobales_.size());
}

ResultadoCelda SesionRepl::evaluar(const std::string& fuente) {
    ResultadoCelda resultado;
    if (!jit_) {
        resultado.estado = EstadoCelda::ErrorInterno;
        resultado.mensaje = errorInicial_;
        errores_ << "Error: el REPL no pudo iniciar el JIT: " << errorInicial_ << '\n';
        return resultado;
    }

    // 1. Léxico/sintáctico de la celda aislada.
    Lexer lexer(fuente);
    Parser parser(lexer);
    Parser::ResultadoParseo parseo = parser.parseParaRepl();
    if (!parseo.programa) {
        if (parseo.incompleto) {
            resultado.estado = EstadoCelda::Incompleta;
            return resultado;
        }
        resultado.estado = EstadoCelda::ErrorSintaxis;
        resultado.mensaje = parseo.mensaje;
        if (!parseo.mensaje.empty())
            errores_ << diagnosticoSintaxis(parseo.mensaje, parseo.linea) << '\n';
        return resultado;
    }
    std::unique_ptr<Programa> celda = std::move(parseo.programa);

    ResolutorModulos::elevarFuncionesAnidadas(*celda);
    if (!ResolutorModulos::adaptarIncluirComoModulo(*celda)) {
        resultado.estado = EstadoCelda::ErrorSintaxis;
        return resultado;
    }

    // 2. Snapshots para el rollback de errores de compilación.
    const size_t inicioCelda = acumulado_.sentencias.size();
    const RegistroMacros macrosAntes = macros_;
    const std::set<std::string> incluidosAntes = archivosIncluidos_;
    auto revertir = [&]() {
        acumulado_.sentencias.resize(inicioCelda);
        macros_ = macrosAntes;
        archivosIncluidos_ = incluidosAntes;
    };

    // 3. Módulos: sin manglar las declaraciones propias de la celda (D9).
    if (ResolutorModulos::participaDeModulos(*celda)) {
        celda = ResolutorModulos::resolverProyecto(
            std::move(celda), rutaPseudoCelda().generic_string(), /*manglarEntrada=*/false);
        if (!celda) {
            revertir();
            resultado.estado = EstadoCelda::ErrorSintaxis;
            return resultado;
        }
    }

    // 4. `incluir "archivo.lat"`, compartiendo los archivos ya incluidos.
    if (!procesarInclusionesLat(*celda, fs::current_path().generic_string(),
                                archivosIncluidos_)) {
        revertir();
        resultado.estado = EstadoCelda::ErrorSintaxis;
        return resultado;
    }

    // 5. Macros, con el registro persistente de la sesión.
    {
        std::ostringstream reporte;
        if (!ExpandidorMacros::expandir(*celda, reporte, &macros_)) {
            revertir();
            resultado.estado = EstadoCelda::ErrorSintaxis;
            return resultado;
        }
        std::string texto = reporte.str();
        if (!texto.empty()) {
            salida_ << texto;
            salida_.flush();
        }
    }

    // 6. Agregar al AST acumulado.
    for (auto& s : celda->sentencias) acumulado_.sentencias.push_back(std::move(s));

    if (acumulado_.sentencias.size() == inicioCelda) {
        // Celda vacía o solo definiciones de macro (ya en el registro).
        celdasFuente_.push_back(fuente);
        resultado.estado = EstadoCelda::Ok;
        return resultado;
    }

    // 7. Análisis semántico del AST acumulado completo (puro; D2).
    AnalizadorSemantico semantico;
    if (!semantico.analizar(acumulado_)) {
        revertir();
        resultado.estado = EstadoCelda::ErrorSemantico;
        return resultado;
    }

    // 8. Generación del módulo de la celda.
    OpcionesGeneracionRepl opciones;
    const std::string sufijo = std::to_string(indiceCelda_);
    opciones.prefijoSimbolos = "__latino_celda_" + sufijo + "_";
    opciones.nombreFuncionCelda = "__latino_celda_" + sufijo;
    opciones.variablesDefinidas = simbolos_.variables;
    opciones.funcionesDefinidas = simbolos_.funciones;
    opciones.metodosDefinidos = simbolos_.metodos;
    opciones.tiposDefinidos = simbolos_.tipos;
    opciones.enumsDefinidos = simbolos_.enums;
    opciones.inicioSentenciasCelda = inicioCelda;
    opciones.primeraCelda = (indiceCelda_ == 0);
    opciones.capturarResultado =
        dynamic_cast<ExprSentencia*>(acumulado_.sentencias.back().get()) != nullptr;

    std::unique_ptr<llvm::Module> modulo;
    std::unique_ptr<llvm::LLVMContext> contexto;
    {
        GeneradorLLVM generador;
        modulo = generador.generarCelda(acumulado_, opciones);
        if (!modulo) {
            revertir();
            resultado.estado = EstadoCelda::ErrorInterno;
            resultado.mensaje = "el módulo LLVM de la celda no pasó la verificación";
            errores_ << "Error interno: " << resultado.mensaje << '\n';
            return resultado;
        }
        contexto = generador.tomarContexto();
    }

    std::string errorJit;
    if (!jit_->agregarModulo(std::move(modulo), std::move(contexto), &errorJit)) {
        revertir();
        resultado.estado = EstadoCelda::ErrorInterno;
        resultado.mensaje = errorJit;
        errores_ << "Error del JIT al agregar la celda: " << errorJit << '\n';
        return resultado;
    }

    // 9. Commit: los símbolos definidos por este módulo ya existen en el JIT.
    recolectarSimbolos(&simbolos_);
    actualizarRaices();
    celdasFuente_.push_back(fuente);
    ++indiceCelda_;

    // 10. Ejecutar la celda bajo la barrera de recuperación (D5).
    void* direccion = jit_->buscar(opciones.nombreFuncionCelda, &errorJit);
    if (!direccion) {
        resultado.estado = EstadoCelda::ErrorInterno;
        resultado.mensaje = errorJit;
        errores_ << "Error interno: no se encontró " << opciones.nombreFuncionCelda
                 << ": " << errorJit << '\n';
        return resultado;
    }
    std::string errorBarrera;
    if (!ejecutarConBarrera(direccion, &errorBarrera)) {
        if (!errorBarrera.empty()) {
            resultado.estado = EstadoCelda::ErrorInterno;
            resultado.mensaje = errorBarrera;
            errores_ << "Error interno: " << errorBarrera << '\n';
            return resultado;
        }
        // El runtime ya imprimió el diagnóstico y restauró sus raíces.
        resultado.estado = EstadoCelda::ErrorRuntime;
        return resultado;
    }

    // 11. Eco estilo Julia: `ans` ya lo actualizó el código generado.
    if (void* direccionResultado = jit_->buscar("__repl_resultado", nullptr)) {
        LatValor* valor = reinterpret_cast<LatValor*>(direccionResultado);
        if (valor->tipo != LAT_NULO) {
            char* texto = lat_a_cadena(*valor);
            if (texto) {
                salida_ << texto << '\n';
                std::free(texto);
            }
            salida_.flush();
            resultado.huboResultado = true;
        }
    }
    return resultado;
}

bool SesionRepl::ejecutarConBarrera(void* direccion, std::string* error) {
    // D5: la llamada JIT no puede tener objetos C++ con destructor no trivial
    // vivos en el marco que recupera el error.
    FnCelda fn = reinterpret_cast<FnCelda>(direccion);
    lat_repl_entrar();
#ifdef _WIN32
    ContextoCelda contexto{fn, fibraHost_};
    void* fibraCelda = CreateFiber(0, ejecutarCeldaFibra, &contexto);
    if (!fibraCelda) {
        *error = "no se pudo crear la fibra de la celda";
        lat_repl_salir();
        return false;
    }
    lat_repl_instalar_fibra(fibraHost_);
    SwitchToFiber(fibraCelda);
    const bool ok = !lat_repl_activo();
    if (!ok) lat_repl_restaurar();
    DeleteFiber(fibraCelda);
    return ok;
#else
    if (setjmp(*lat_repl_buffer()) == 0) {
        fn();
        lat_repl_salir();
        return true;
    }
    lat_repl_restaurar();
    return false;
#endif
}

bool SesionRepl::guardar(const std::string& ruta, std::string* motivo) const {
    errno = 0;
    std::ofstream archivo(ruta, std::ios::binary | std::ios::trunc);
    if (!archivo) {
        if (motivo) {
            *motivo = errno != 0
                          ? std::strerror(errno)
                          : "no se pudo abrir el archivo para escritura";
        }
        return false;
    }
    for (size_t i = 0; i < celdasFuente_.size(); ++i) {
        if (i > 0) archivo << "\n\n";
        archivo << celdasFuente_[i];
    }
    archivo.flush();
    if (!archivo) {
        if (motivo) *motivo = "no se pudo escribir el contenido";
        return false;
    }
    return true;
}

ResultadoCelda SesionRepl::cargar(const std::string& ruta) {
    errno = 0;
    std::ifstream archivo(ruta, std::ios::binary);
    if (!archivo) {
        const std::string motivo =
            errno != 0 ? std::strerror(errno) : "no se pudo abrir el archivo";
        ResultadoCelda resultado;
        resultado.estado = EstadoCelda::ErrorInterno;
        resultado.mensaje = "no se pudo abrir '" + ruta + "': " + motivo;
        errores_ << "Error: " << resultado.mensaje << '\n';
        return resultado;
    }
    std::ostringstream contenido;
    contenido << archivo.rdbuf();
    return evaluar(contenido.str());
}

void SesionRepl::reiniciar() {
    // D11: libera todo el runtime (también el registro de enums) y empieza de
    // cero. El LLJIT anterior no se destruye en Windows (riesgo de
    // desenrollado): queda jubilado y su memoria crece por reinicio.
    lat_liberar_todo();

    if (jit_) jitsJubilados_.push_back(std::move(jit_));
    celdasGlobales_.clear();
    indiceCelda_ = 0;
    acumulado_.sentencias.clear();
    celdasFuente_.clear();
    simbolos_ = Simbolos{};
    macros_ = RegistroMacros{};
    archivosIncluidos_.clear();
    errorInicial_.clear();

    jit_ = SesionJit::crear(&errorInicial_);
    if (!jit_) return;
    crearPreludio();
    actualizarRaices();
}
