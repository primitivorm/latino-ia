// ast.h
//
// Árbol de Sintaxis Abstracta (AST) del lenguaje Latino.
//
// Diseño: jerarquía de nodos con el patrón Visitante. Toda fase que recorra el
// árbol (impresor de depuración, análisis semántico, generador de código C) se
// implementa como una subclase de `Visitante`, sin tocar las clases de nodo.
//
// Propiedad de la memoria: cada nodo posee a sus hijos mediante std::unique_ptr.

#ifndef AST_H
#define AST_H

#include <memory>
#include <string>
#include <vector>

// --- Tipado gradual opcional -----------------------------------------------
// Tipos de anotación que el usuario puede escribir junto a una variable o
// parámetro de función (p.ej.  n: numero = 42  ó  funcion f(a: cadena): logico).
// Ninguno == sin anotación; la variable sigue siendo completamente dinámica.
// Arreglo == arreglo de tamaño fijo tipado (estilo C#): numero[] / MiClase[].
enum class TipoAnotado {
    Ninguno,
    Numero,
    Cadena,
    Logico,
    Lista,
    Dic,
    Nulo,
    Objeto,  // NUEVO: tipo personalizado (clase/estructura/interfaz)
    Arreglo  // Arreglo fijo tipado: numero[], cadena[], MiClase[], etc.
};

// Declaración adelantada y alias de puntero de expresión (necesario antes de
// ParamFuncion: un hilo captura argumentos por valor como Expresión).
struct Expresion;
using ExprPtr = std::unique_ptr<Expresion>;

// Parámetro de función con anotación de tipo opcional.
struct ParamFuncion {
    std::string nombre;
    // PLAN_HILOS.md: expresión evaluada en el hilo creador para inicializar el
    // parámetro (captura por valor). Vacío en parámetros de función/método.
    std::shared_ptr<Expresion> valorInicial;
    // Valor por defecto (estilo TypeScript): si el llamador omite el argumento,
    // se evalúa esta expresión en el sitio de llamada. Vacío == requerido,
    // salvo que `opcional` sea true (entonces se enlaza `nulo`).
    std::shared_ptr<Expresion> valorDefecto;
    // Parámetro opcional (`x?: tipo`): equivale a un valor por defecto `nulo`.
    bool opcional = false;
    TipoAnotado tipo = TipoAnotado::Ninguno;
    std::string tipoClase;        // nombre de clase si tipo == Objeto
    std::vector<std::string> tipoArgs;  // PLAN_GENERICOS.md: argumentos entre <> de tipoClase (p.ej. "Pila<numero>")
    TipoAnotado tipoElemento = TipoAnotado::Ninguno;  // tipo de elemento si tipo == Arreglo
    std::string tipoElementoClase;  // nombre de clase si tipoElemento == Objeto
    std::vector<long long> tamanosArreglo; // [5], [3,4] para multidimensional; vacío si no especificado
    // Paso por referencia al estilo C++ (sólo parámetros de función/fun de nivel
    // superior; se rechazan en métodos y funciones anónimas en el análisis
    // semántico). esReferenciaConst implica esReferencia.
    //   "Tipo&"      -> esReferencia = true,  esReferenciaConst = false (se puede modificar el original)
    //   "const Tipo&"-> esReferencia = true,  esReferenciaConst = true  (sólo lectura)
    bool esReferencia = false;
    bool esReferenciaConst = false;
};

// --- FFI con C al estilo de Rust (PLAN_FFI.md) -----------------------------
// Vocabulario de tipos de una firma "externo", distinto de TipoAnotado: los
// tipos de TipoAnotado describen un LatValor dinámico verificado en runtime;
// los de TipoFFI describen el tipo C real de un parámetro/retorno nativo.
// Numero/Logico/Cadena/Nulo se reutilizan (mapeo exacto y sin pérdida contra
// double/int/const char*/void); Entero*/Natural*/Puntero son exclusivos de
// FFI (ver tabla de tipos en PLAN_FFI.md).
enum class TipoFFI {
    Numero,     // double            (== LAT_NUMERO)
    Real32,     // float             (== LAT_NUMERO, se trunca/almacena como double)
    Logico,     // int (0/1)         (== LAT_LOGICO)
    Cadena,     // const char*       (== LAT_CADENA, terminada en nulo)
    Nulo,       // void, solo como tipo de retorno
    Entero8,
    Entero16,
    Entero32,
    Entero64,
    Natural8,
    Natural16,
    Natural32,
    Natural64,
    Puntero     // void* opaco       (nuevo LAT_PUNTERO en runtime)
};

// Parámetro de una firma "externo": nombre + tipo FFI (sin valor por defecto).
struct ParamFFI {
    std::string nombre;
    TipoFFI tipo = TipoFFI::Numero;
    int linea = 0;
};

// Una firma de función dentro de un bloque "externo" (sin cuerpo):
//   funcion nombre(param0: TipoFFI, ...): TipoFFI
struct FuncionExterna {
    std::string nombre;
    std::vector<ParamFFI> parametros;
    TipoFFI tipoRetorno = TipoFFI::Nulo;
    int linea = 0;
};

// --- Genéricos (PLAN_GENERICOS.md: clase/estructura/interfaz/funcion<T>) ---
// Un parámetro de tipo declarado entre <> (p.ej. el "T" de "clase Pila<T>"),
// con sus restricciones ("bounds") opcionales: nombres de interfaces que el
// tipo concreto sustituido debe implementar. Puede llenarse tanto desde la
// sintaxis inline (T: Comparable + Imprimible) como desde una cláusula
// "donde" al final de la firma.
struct ParametroGenerico {
    std::string nombre;
    std::vector<std::string> bounds;
    int linea = 0;
};

// --- Módulos (PLAN_MODULOS.md: exportar / importar) ------------------------
// Forma de un "importar": nombrado con alias, espacio de nombres completo, o
// por defecto. Ver "Sintaxis propuesta" en input/PLAN_MODULOS.md.
enum class TipoImportar {
    Nombrado,    // importar { a, b como c } desde "ruta"
    Espacio,     // importar * como ns desde "ruta"
    PorDefecto   // importar Nombre desde "ruta"
};

// Un nombre importado/re-exportado, con su alias local opcional.
// alias == origen cuando no hay "como".
struct NombreImportado {
    std::string origen;
    std::string alias;
};

// --- Declaraciones adelantadas de todos los nodos concretos ---------------
struct LitNumero;
struct LitCadena;
struct LitLogico;
struct LitNulo;
struct Identificador;
struct Binaria;
struct Unaria;
struct PostOperador;
struct Ternaria;
struct AccesoIndice;
struct AccesoMiembro;
struct Llamada;
struct ListaLiteral;
struct DiccionarioLiteral;
struct VarArgs;

// Nuevos nodos POO
struct NuevoExpr;
struct EsExpr;
struct AccesoEste;

struct Programa;
struct Incluir;
struct ImportarDecl;
struct ExportarDesde;
struct Asignacion;
struct ExprSentencia;
struct Si;
struct Elegir;
struct Desde;
struct Para;
struct Mientras;
struct Repetir;
struct Romper;
struct Continuar;
struct FuncionDef;
struct FuncionAnonima;
struct Retornar;

// Declaraciones adelantadas para definiciones de tipos (clase/estructura/interfaz)
struct ClaseDef;
struct EstructuraDef;
struct InterfazDef;
struct LlamadaBase;

// Declaraciones adelantadas para enumeradores
struct EnumDef;

// Declaraciones adelantadas para FFI (PLAN_FFI.md)
struct ExternoBloque;
struct InseguroBloque;

// Declaraciones adelantadas para hilos (al estilo de C#, PLAN_HILOS.md)
struct HiloDef;
struct Esperar;
struct Bloquear;

// Declaraciones adelantadas para macros estilo Julia (PLAN_MACROS.md)
struct MacroDef;
struct MacroInvocacion;
struct CitaExpr;
struct InterpolacionExpr;
struct SimboloExpr;
struct BloqueMacroExpr;
struct FragmentoExpr;
struct Lanzar;
struct IntentarAtrapar;
struct IrA;
struct Etiqueta;

// --- Interfaz del Visitante -----------------------------------------------
struct Visitante {
    virtual ~Visitante() = default;

    // Expresiones
    virtual void visitar(LitNumero&) = 0;
    virtual void visitar(LitCadena&) = 0;
    virtual void visitar(LitLogico&) = 0;
    virtual void visitar(LitNulo&) = 0;
    virtual void visitar(Identificador&) = 0;
    virtual void visitar(Binaria&) = 0;
    virtual void visitar(Unaria&) = 0;
    virtual void visitar(PostOperador&) = 0;
    virtual void visitar(Ternaria&) = 0;
    virtual void visitar(AccesoIndice&) = 0;
    virtual void visitar(AccesoMiembro&) = 0;
    virtual void visitar(Llamada&) = 0;
    virtual void visitar(ListaLiteral&) = 0;
    virtual void visitar(DiccionarioLiteral&) = 0;
    virtual void visitar(VarArgs&) = 0;
    virtual void visitar(FuncionAnonima&) = 0;  // función anónima como expresión

    // Visitantes por defecto para nodos POO (no-op aquí para no romper visitantes existentes)
    virtual void visitar(ClaseDef&) {}
    virtual void visitar(EstructuraDef&) {}
    virtual void visitar(InterfazDef&) {}
    virtual void visitar(NuevoExpr&) {}
    virtual void visitar(EsExpr&) {}
    virtual void visitar(AccesoEste&) {}
    virtual void visitar(LlamadaBase&) {}
    virtual void visitar(EnumDef&) {}  // enumerador: enum Nombre: ... fin

    // Sentencias
    virtual void visitar(Programa&) = 0;
    virtual void visitar(Incluir&) {}   // no-op por defecto; los visitantes que no la necesiten no deben sobreescribirla
    // no-op por defecto: el ResolutorModulos los consume y elimina del árbol
    // antes de AnalizadorSemantico/GeneradorC/GeneradorLLVM (PLAN_MODULOS.md)
    virtual void visitar(ImportarDecl&) {}
    virtual void visitar(ExportarDesde&) {}
    // Visitantes por defecto para FFI (PLAN_FFI.md): no-op aquí, igual que
    // ClaseDef/EstructuraDef/InterfazDef, para no romper visitantes existentes
    // hasta que el análisis semántico/codegen los implementen (F4/F5/F6).
    virtual void visitar(ExternoBloque&) {}
    virtual void visitar(InseguroBloque&) {}
    // Visitantes por defecto para hilos (PLAN_HILOS.md): no-op, igual que en
    // FFI/POO, para no romper visitantes que no necesitan saber de ellos.
    virtual void visitar(HiloDef&) {}
    virtual void visitar(Esperar&) {}
    virtual void visitar(Bloquear&) {}
    // Visitantes por defecto para macros (PLAN_MACROS.md): no-op, como en
    // FFI/POO. El ExpandidorMacros consume y elimina estos nodos antes de que
    // lleguen al análisis semántico o a los backends.
    virtual void visitar(MacroDef&) {}
    virtual void visitar(MacroInvocacion&) {}
    virtual void visitar(CitaExpr&) {}
    virtual void visitar(InterpolacionExpr&) {}
    virtual void visitar(SimboloExpr&) {}
    virtual void visitar(BloqueMacroExpr&) {}
    virtual void visitar(FragmentoExpr&) {}
    virtual void visitar(Asignacion&) = 0;
    virtual void visitar(ExprSentencia&) = 0;
    virtual void visitar(Si&) = 0;
    virtual void visitar(Elegir&) = 0;
    virtual void visitar(Desde&) = 0;
    virtual void visitar(Para&) = 0;
    virtual void visitar(Mientras&) = 0;
    virtual void visitar(Repetir&) = 0;
    virtual void visitar(Romper&) = 0;
    virtual void visitar(Continuar&) = 0;
    virtual void visitar(IrA&) = 0;
    virtual void visitar(Etiqueta&) = 0;
    virtual void visitar(FuncionDef&) = 0;
    virtual void visitar(Retornar&) = 0;
    virtual void visitar(Lanzar&) {}
    virtual void visitar(IntentarAtrapar&) {}
};

// --- Clases base -----------------------------------------------------------
struct Nodo {
    int linea = 0;
    // Uso interno del expandedor de macros (PLAN_MACROS.md): true en los
    // subárboles inyectados con esc(), que por tanto no se renombran en la
    // pasada de higiene. Los backends lo ignoran.
    bool macroEscapado = false;
    virtual ~Nodo();  // anclaje de vtable definido en ast.cpp
    virtual void aceptar(Visitante& v) = 0;
};

struct Expresion : Nodo {};
struct Sentencia : Nodo {};

using SentPtr = std::unique_ptr<Sentencia>;
using ListaSent = std::vector<SentPtr>;

// Modificadores de acceso para campos y métodos (publico/privado/protegido)
enum class ModificadorAcceso {
    Publico,
    Privado,
    Protegido
};

// Declaración de un campo (propiedad) dentro de una clase/estructura
struct CampoDef {
    std::string nombre;
    TipoAnotado tipoAnotado = TipoAnotado::Ninguno;
    std::string tipoClase;        // nombre de clase si tipoAnotado == Objeto
    std::vector<std::string> tipoArgs;  // PLAN_GENERICOS.md: argumentos entre <> de tipoClase
    TipoAnotado tipoElemento = TipoAnotado::Ninguno;  // tipo de elemento si tipoAnotado == Arreglo
    std::string tipoElementoClase;  // nombre de clase si tipoElemento == Objeto
    std::vector<long long> tamanosArreglo;
    ModificadorAcceso acceso = ModificadorAcceso::Publico;
    bool esEstatico = false;
    ExprPtr valorDefecto;         // valor por defecto (opcional)
    int linea = 0;
};

// Declaración de un método dentro de una clase/estructura/interfaz
struct MetodoDef {
    std::string nombre;
    std::vector<ParamFuncion> parametros;
    TipoAnotado tipoRetorno = TipoAnotado::Ninguno;
    std::string tipoRetornoClase;  // nombre de clase como tipo retorno
    std::vector<std::string> tipoRetornoArgs;  // PLAN_GENERICOS.md: argumentos entre <> de tipoRetornoClase
    TipoAnotado tipoRetornoElemento = TipoAnotado::Ninguno;  // elemento si tipoRetorno == Arreglo
    std::string tipoRetornoElementoClase;
    std::vector<long long> tamanosRetornoArreglo;
    std::vector<ParametroGenerico> genericos;  // PLAN_GENERICOS.md: <T, U: Bound> propio del método
    ModificadorAcceso acceso = ModificadorAcceso::Publico;
    bool esEstatico = false;
    bool esAbstracto = false;
    bool esSobreescritura = false; // marcado con `sobreescribir`
    bool esConstructor = false;    // nombre == nombre de la clase
    ListaSent cuerpo;              // vacío si es abstracto o de interfaz
    int linea = 0;
};

// Macro de conveniencia para implementar `aceptar` en cada nodo concreto.
#define LATINO_ACEPTAR \
    void aceptar(Visitante& v) override { v.visitar(*this); }

// --- Expresiones -----------------------------------------------------------

// Literal numérico. Latino usa double; `esEntero` recuerda si el literal se
// escribió sin parte decimal (útil para formatear la salida).
struct LitNumero : Expresion {
    double valor = 0.0;
    bool esEntero = true;
    std::string lexema;  // texto original (para emitir el literal C exacto)
    LATINO_ACEPTAR
};

struct LitCadena : Expresion {
    std::string valor;  // sin las comillas
    LATINO_ACEPTAR
};

struct LitLogico : Expresion {
    bool valor = false;  // cierto/verdadero -> true, falso -> false
    LATINO_ACEPTAR
};

struct LitNulo : Expresion {
    LATINO_ACEPTAR
};

struct Identificador : Expresion {
    std::string nombre;
    LATINO_ACEPTAR
};

// Operación binaria: izq <op> der.  op es el lexema del operador
// (p.ej. "+", "..", "==", "&&", "^").
struct Binaria : Expresion {
    std::string op;
    ExprPtr izq;
    ExprPtr der;
    LATINO_ACEPTAR
};

// Operador unario prefijo (p.ej. "-x").
struct Unaria : Expresion {
    std::string op;
    ExprPtr operando;
    LATINO_ACEPTAR
};

// Operador postfijo: i++ / i-- (en Latino sólo válidos en post).
struct PostOperador : Expresion {
    std::string op;  // "++" o "--"
    ExprPtr operando;
    LATINO_ACEPTAR
};

// Operador ternario: (condicion) ? siCierto : siFalso
struct Ternaria : Expresion {
    ExprPtr condicion;
    ExprPtr siCierto;
    ExprPtr siFalso;
    LATINO_ACEPTAR
};

// Acceso por índice: objeto[indice]  (listas y diccionarios).
struct AccesoIndice : Expresion {
    ExprPtr objeto;
    ExprPtr indice;
    LATINO_ACEPTAR
};

// Acceso a miembro: objeto.miembro
struct AccesoMiembro : Expresion {
    ExprPtr objeto;
    std::string miembro;
    LATINO_ACEPTAR
};

// Llamada a función: destino(arg0, arg1, ...)
struct Llamada : Expresion {
    ExprPtr destino;
    std::vector<ExprPtr> argumentos;
    std::vector<std::string> tipoArgsExplicitos;  // PLAN_GENERICOS.md: turbofish destino::<T, U>(...)
    LATINO_ACEPTAR
};

// Literal de lista: [a, b, c]
struct ListaLiteral : Expresion {
    std::vector<ExprPtr> elementos;
    LATINO_ACEPTAR
};

// Par clave-valor de un diccionario literal.
struct ParDic {
    ExprPtr clave;
    ExprPtr valor;
};

// Literal de diccionario: { clave: valor, ... }
struct DiccionarioLiteral : Expresion {
    std::vector<ParDic> pares;
    LATINO_ACEPTAR
};

// El "..." usado dentro de [...] para recolectar los argumentos variables.
struct VarArgs : Expresion {
    LATINO_ACEPTAR
};

// Función anónima como expresión:  fun (p0, p1, ...) ... fin
// No tiene nombre; su valor es un LatValor de tipo LAT_FUNCION que se puede
// asignar a una variable, meter en una lista/diccionario o llamar directamente.
struct FuncionAnonima : Expresion {
    std::vector<ParamFuncion> parametros;
    bool variadico = false;
    ListaSent cuerpo;
    LATINO_ACEPTAR
};

// --- Sentencias ------------------------------------------------------------

// Raíz del árbol: lista de sentencias del programa.
struct Programa : Sentencia {
    ListaSent sentencias;
    LATINO_ACEPTAR
};

// incluir "nombre"  o  incluir "archivo.lat"
struct Incluir : Sentencia {
    std::string modulo;  // nombre de la librería o ruta del archivo .lat
    LATINO_ACEPTAR
};

// importar { a, b como c } desde "ruta"        (tipo == Nombrado)
// importar * como ns desde "ruta"              (tipo == Espacio, usa aliasEspacio)
// importar Nombre desde "ruta"                 (tipo == PorDefecto, usa nombreLocal)
// Ver PLAN_MODULOS.md. El ResolutorModulos resuelve y elimina este nodo del
// árbol antes del análisis semántico; no requiere visitar() en los backends.
struct ImportarDecl : Sentencia {
    std::string ruta;
    TipoImportar tipo = TipoImportar::Nombrado;
    std::vector<NombreImportado> nombres;  // usado si tipo == Nombrado
    std::string aliasEspacio;              // usado si tipo == Espacio
    std::string nombreLocal;               // usado si tipo == PorDefecto
    LATINO_ACEPTAR
};

// exportar { a, b como c } desde "ruta"   (re-export / barril, sin binding local)
// Ver PLAN_MODULOS.md.
struct ExportarDesde : Sentencia {
    std::string ruta;
    std::vector<NombreImportado> nombres;  // origen en el módulo referenciado -> alias re-exportado
    LATINO_ACEPTAR
};

// Asignación (posiblemente múltiple): destinos = valores
//   a = 1                -> 1 destino, 1 valor
//   a, b, c = 1, 2, 3    -> 3 destinos, 3 valores
//   n: numero = 42       -> 1 destino con tipo anotado
// Cada destino es una expresión-lvalue (Identificador, AccesoIndice, AccesoMiembro).
// tiposDestino[i] corresponde a destinos[i]; Ninguno == sin anotación.
struct Asignacion : Sentencia {
    std::vector<ExprPtr> destinos;
    std::vector<ExprPtr> valores;
    std::vector<TipoAnotado> tiposDestino;
    std::vector<TipoAnotado> tiposElementoDestino;  // elemento si tiposDestino[i] == Arreglo
    std::vector<std::string> tiposElementoClaseDestino;  // clase de elemento si Objeto
    std::vector<std::vector<long long>> tamanosDestinoArreglo; // dims por destino
    bool esVar = false;
    bool esConst = false;
    bool exportado = false;  // PLAN_MODULOS.md: prefijo "exportar" en nivel superior
    bool esDefecto = false;  // "exportar por defecto ..."
    // "global": solo válida a nivel superior del módulo (fuera de cualquier
    // función/método). A diferencia de var/const, una variable "global" no
    // se sombrea al asignarle dentro de una función/método -- la asignación
    // muta la celda real de nivel superior (ver excluir()/recolectarVariables
    // en compiler.cpp/compiler_llvm.cpp).
    bool esGlobal = false;
    LATINO_ACEPTAR
};

// Sentencia-expresión: una expresión usada como sentencia (p.ej. escribir(x), i++).
struct ExprSentencia : Sentencia {
    ExprPtr expr;
    LATINO_ACEPTAR
};

// Rama "osi" de un si: condición + cuerpo.
struct RamaOsi {
    ExprPtr condicion;
    ListaSent cuerpo;
};

// si / osi* / sino?
struct Si : Sentencia {
    ExprPtr condicion;
    ListaSent entonces;
    std::vector<RamaOsi> osis;
    ListaSent sino;
    bool tieneSino = false;
    LATINO_ACEPTAR
};

// Un caso de un elegir: uno o más valores + cuerpo.
// Soporta "caso 'A', 'B':" (múltiples valores comparten el mismo cuerpo).
struct CasoElegir {
    std::vector<ExprPtr> valores;
    ListaSent cuerpo;
};

// elegir(opcion) caso..: ... defecto/otro: ...
struct Elegir : Sentencia {
    ExprPtr opcion;
    std::vector<CasoElegir> casos;
    ListaSent defecto;
    bool tieneDefecto = false;
    LATINO_ACEPTAR
};

// desde(inicio; condicion; incremento) ... fin
struct Desde : Sentencia {
    SentPtr inicio;        // p.ej. Asignacion  i = 0
    ExprPtr condicion;     // p.ej. i <= 10
    SentPtr incremento;    // p.ej. ExprSentencia  i++  ó  Asignacion i = i + 10
    ListaSent cuerpo;
    LATINO_ACEPTAR
};

// para variable en rango(...) ... fin
struct Para : Sentencia {
    std::string variable;
    ExprPtr iterable;
    ListaSent cuerpo;
    LATINO_ACEPTAR
};

// mientras condicion ... fin
struct Mientras : Sentencia {
    ExprPtr condicion;
    ListaSent cuerpo;
    LATINO_ACEPTAR
};

// repetir ... hasta condicion
struct Repetir : Sentencia {
    ListaSent cuerpo;
    ExprPtr condicionHasta;
    LATINO_ACEPTAR
};

// romper
struct Romper : Sentencia {
    LATINO_ACEPTAR
};

// continuar
struct Continuar : Sentencia {
    LATINO_ACEPTAR
};

// ir_a nombre  (goto al estilo de C++)
struct IrA : Sentencia {
    std::string nombre;
    LATINO_ACEPTAR
};

// nombre:  (etiqueta de destino para ir_a)
struct Etiqueta : Sentencia {
    std::string nombre;
    LATINO_ACEPTAR
};

// funcion/fun nombre(param0, param1, ...) ... fin
// Soporta anotaciones de tipo opcionales en parámetros y tipo de retorno:
//   funcion suma(a: numero, b: numero): numero
struct FuncionDef : Sentencia {
    std::string nombre;
    std::vector<ParametroGenerico> genericos;  // PLAN_GENERICOS.md: <T, U: Bound>
    std::vector<ParamFuncion> parametros;
    TipoAnotado tipoRetorno = TipoAnotado::Ninguno;
    std::string tipoRetornoClase;  // nombre de clase si tipoRetorno == Objeto
    std::vector<std::string> tipoRetornoArgs;  // PLAN_GENERICOS.md: argumentos entre <> de tipoRetornoClase
    TipoAnotado tipoRetornoElemento = TipoAnotado::Ninguno;  // elemento si tipoRetorno == Arreglo
    std::string tipoRetornoElementoClase;
    std::vector<long long> tamanosRetornoArreglo;
    bool variadico = false;  // true si el último parámetro es "..."
    ListaSent cuerpo;
    bool exportado = false;  // PLAN_MODULOS.md: prefijo "exportar"
    bool esDefecto = false;  // "exportar por defecto funcion ..."
    bool inseguro = false;   // PLAN_FFI.md: "funcion inseguro nombre(...)"
    bool esGlobal = false;   // "global funcion nombre(...)" / "global fun nombre(...)"
    LATINO_ACEPTAR
};

// regresar/retornar/ret  [valor1, valor2, ...]
// Múltiples valores de retorno al estilo Go: se empaquetan en una lista que el
// llamador puede desempaquetar en una asignación múltiple ("a, b = f()").
struct Retornar : Sentencia {
    std::vector<ExprPtr> valores;  // vacío == retornar sin valor (nulo)
    LATINO_ACEPTAR
};

// --- Excepciones (input/PLAN_EXCEPCIONES.md) ------------------------------

// lanzar expresion
// Lanza una excepción en runtime. `excepcion` debe evaluarse a un objeto
// (típicamente una instancia de Error o subclase), pero el compilador no
// obliga a envolver la llamada en intentar/atrapar (todo es unchecked).
struct Lanzar : Sentencia {
    ExprPtr excepcion;
    LATINO_ACEPTAR
};

// Rama de un atrapar: "atrapar (ident : TipoClase?) { cuerpo }"
struct RamaAtrapar {
    std::string variable;   // nombre de la variable que recibe la excepción
    std::string tipoClase;  // "" = atrapar cualquier tipo
    ListaSent cuerpo;
    // No hereda de Nodo: es un auxiliar, no un nodo del árbol por sí mismo.
};

// intentar { ... } atrapar (e: Tipo) { ... } [atrapar ...]* [finalmente { ... }] fin
// Todas las excepciones son unchecked: no hay exigencia de captura en tiempo
// de compilación. @lanzar es solo metadata/documentación.
struct IntentarAtrapar : Sentencia {
    ListaSent intento;
    std::vector<RamaAtrapar> capturas;
    ListaSent finalmente;
    LATINO_ACEPTAR
};

// --- Nodos añadidos para POO ----------------------------------------------

// clase NombreClase [extiende Padre] [implementa I1, I2, ...]
//     campos...
//     metodos...
// fin
struct ClaseDef : Sentencia {
    std::string nombre;
    std::vector<ParametroGenerico> genericos;    // PLAN_GENERICOS.md: <T, U: Bound>
    std::string padre;                           // "" si no hereda
    std::vector<std::string> interfaces;         // interfaces implementadas
    bool esAbstracta = false;
    std::vector<CampoDef> campos;
    std::vector<MetodoDef> metodos;
    bool exportado = false;  // PLAN_MODULOS.md: prefijo "exportar"
    bool esDefecto = false;  // "exportar por defecto clase ..."
    LATINO_ACEPTAR
};

// estructura NombreEstructura
//     campos...
//     metodos...
// fin
struct EstructuraDef : Sentencia {
    std::string nombre;
    std::vector<ParametroGenerico> genericos;  // PLAN_GENERICOS.md: <T, U: Bound>
    std::vector<CampoDef> campos;
    std::vector<MetodoDef> metodos;
    bool exportado = false;  // PLAN_MODULOS.md: prefijo "exportar"
    bool esDefecto = false;
    LATINO_ACEPTAR
};

// interfaz NombreInterfaz
//     firmas de metodos...
// fin
struct InterfazDef : Sentencia {
    std::string nombre;
    std::vector<ParametroGenerico> genericos;  // PLAN_GENERICOS.md: <T, U: Bound>
    std::vector<MetodoDef> metodos;  // todos sin cuerpo
    bool exportado = false;  // PLAN_MODULOS.md: prefijo "exportar"
    bool esDefecto = false;
    LATINO_ACEPTAR
};

// nuevo NombreClase(arg1, arg2, ...)
// nuevo NombreClase<TipoArg, ...>(arg1, arg2, ...)  (PLAN_GENERICOS.md)
// nuevo numero[5] / nuevo MiClase[n]  (arreglo fijo tipado, estilo C#)
struct NuevoExpr : Expresion {
    std::string clase;
    std::vector<std::string> tipoArgs;  // PLAN_GENERICOS.md: argumentos entre <> tras el nombre de clase
    std::vector<ExprPtr> argumentos;
    bool esArreglo = false;  // true para "nuevo Tipo[tamano]"
    TipoAnotado tipoElemento = TipoAnotado::Ninguno;  // tipo de elemento del arreglo
    std::string tipoElementoClase;  // nombre de clase si tipoElemento == Objeto
    ExprPtr tamanoArreglo;  // compat: primera dimensión
    std::vector<ExprPtr> tamanosArreglo; // todas las dimensiones [d1,d2,...]
    LATINO_ACEPTAR
};

// expr es NombreClase
struct EsExpr : Expresion {
    ExprPtr objeto;
    std::string clase;
    LATINO_ACEPTAR
};

// este  (referencia a la instancia actual dentro de un método)
struct AccesoEste : Expresion {
    LATINO_ACEPTAR
};

// base(args...)  (llamada al constructor padre)
struct LlamadaBase : Sentencia {
    std::vector<ExprPtr> argumentos;
    LATINO_ACEPTAR
};

// --- Nodos añadidos para enumeradores --------------------------------------

// enum Nombre:
//     Miembro1 = valor1,
//     Miembro2,
//     ...
// fin
//
// Cada miembro es una constante con nombre cuyo valor es un entero (por
// defecto, el anterior mas uno, empezando en 0).
struct EnumMiembro {
    std::string nombre;
    long long valor = 0;      // valor entero asignado
    bool tieneValor = false;  // true si se especifico "= valor" expresamente
};

struct EnumDef : Sentencia {
    std::string nombre;
    std::vector<EnumMiembro> miembros;
    bool exportado = false;  // PLAN_MODULOS.md: prefijo "exportar" (aceptado sin efecto especial por ahora)
    bool esDefecto = false;
    LATINO_ACEPTAR
};

// --- Nodos añadidos para FFI (PLAN_FFI.md) ---------------------------------

// externo [enlazar "biblioteca"]
//     funcion nombre(param0: TipoFFI, ...): TipoFFI
//     ...
// fin
// Sin "enlazar" (enlazar == ""), se asume que el símbolo ya es resoluble
// contra el runtime C que todo ejecutable Latino enlaza siempre.
struct ExternoBloque : Sentencia {
    std::string enlazar;  // "" si no se especificó "enlazar \"...\""
    std::vector<FuncionExterna> funciones;
    LATINO_ACEPTAR
};

// inseguro ... fin
// Marca un bloque de sentencias habilitado para llamar funciones "externo"
// (chequeo puramente estático, análogo a "unsafe" en Rust — ver Decisión de
// diseño 5 de PLAN_FFI.md).
struct InseguroBloque : Sentencia {
    ListaSent cuerpo;
    LATINO_ACEPTAR
};

// --- Hilos al estilo de C# (PLAN_HILOS.md) ---------------------------------

// hilo nombre(param0, param1, ...) ... fin
// Crea e inicia un hilo. `nombre` es la variable donde se guarda el manejar
// (handle) opaco devuelto por el runtime. Los parámetros se comportan como los
// de una función anónima: son variables locales del cuerpo, inicializadas con
// las expresiones evaluadas en el hilo creador en el momento del arranque.
struct HiloDef : Sentencia {
    std::string nombre;
    std::unique_ptr<FuncionAnonima> cuerpo;
    LATINO_ACEPTAR
};

// esperar expresion  (equivalente a Thread.Join() de C#)
// La expresión debe evaluar a un manejar de hilo creado por `hilo` o por
// `hilos.crear`. Al terminar, el hilo queda marcado como ya esperado.
struct Esperar : Sentencia {
    ExprPtr hilo;
    LATINO_ACEPTAR
};

// bloquear(expresion) ... fin  (equivalente a lock(obj) de C#)
// La expresión debe evaluar a un cerrojo creado con hilos.cerrojo().
struct Bloquear : Sentencia {
    ExprPtr cerrojo;
    ListaSent cuerpo;
    LATINO_ACEPTAR
};

// --- Macros al estilo de Julia (PLAN_MACROS.md) -----------------------------

// macro nombre(p0, p1, ...) ... fin
// Define una funcion que se ejecuta en tiempo de expansion, no en runtime.
// Los parametros reciben EXPRESIONES SIN EVALUAR (AST) y el cuerpo devuelve
// otra expresion que se inserta en el lugar de la invocacion.
struct MacroDef : Sentencia {
    std::string nombre;
    std::vector<std::string> parametros;
    ListaSent cuerpo;
    bool exportado = false;
    LATINO_ACEPTAR
};

// @nombre arg0, arg1, ...
// Invocacion de macro. `argumentos` son los subarboles originales (no se
// evaluan aqui: se pasan como valores Expr al cuerpo de la macro).
struct MacroInvocacion : Expresion {
    std::string nombre;
    std::vector<ExprPtr> argumentos;
    LATINO_ACEPTAR
};

// quote ... fin
// Cuasi-cita: produce una expresion como valor, sin evaluar su contenido.
// Los $ dentro se interpolan en tiempo de expansion.
struct CitaExpr : Expresion {
    ListaSent cuerpo;
    LATINO_ACEPTAR
};

// $expr  (solo tiene sentido dentro de quote o en un cuerpo de macro)
// Se evalua en tiempo de expansion y su valor se inserta en el AST.
struct InterpolacionExpr : Expresion {
    ExprPtr expresion;
    LATINO_ACEPTAR
};

// :nombre  (simbolo, equivalente al Symbol de Julia)
// Se usa como primer argumento de Expr(:llamada, ...) y como nombre en el
// depurado de @expandir_macro.
struct SimboloExpr : Expresion {
    std::string nombre;
    LATINO_ACEPTAR
};

// Nodo interno: bloque de sentencias devuelto por una macro. No se puede
// escribir directamente; `quote` lo produce cuando tiene varias sentencias.
struct BloqueMacroExpr : Expresion {
    ListaSent sentencias;
    LATINO_ACEPTAR
};

// Nodo interno: fragmento inyectado desde la llamada ($expr o esc(expr)).
// `escapado == true` indica que la higiene NO debe renombrar sus variables
// (equivale a esc() de Julia). Se elimina al terminar la expansion.
struct FragmentoExpr : Expresion {
    ExprPtr expresion;
    bool escapado = false;
    LATINO_ACEPTAR
};

#endif  // AST_H
