// parser.cpp

#include "parser.h"

#include <iostream>
#include <set>
#include <stdexcept>
#include <string>

// Excepción interna para abortar el análisis ante el primer error de sintaxis.
namespace {
struct ErrorSintaxis {
    std::string mensaje;
    int linea;
};
}  // namespace

Parser::Parser(Lexer& lexer) : lexer(lexer) {
    actual = lexer.getNextToken();
}

// ---------------------------------------------------------------------------
// Manejo del flujo de tokens
// ---------------------------------------------------------------------------
void Parser::avanzar() {
    if (tieneTokenDevuelto_) {
        actual = tokenDevuelto_;
        tieneTokenDevuelto_ = false;
    } else {
        actual = lexer.getNextToken();
    }
}

TipoAnotado Parser::mapearNombreTipo(const std::string& s) {
    if (s == "numero")  return TipoAnotado::Numero;
    if (s == "cadena")  return TipoAnotado::Cadena;
    if (s == "logico")  return TipoAnotado::Logico;
    if (s == "lista")   return TipoAnotado::Lista;
    if (s == "dic")     return TipoAnotado::Dic;
    if (s == "nulo")    return TipoAnotado::Nulo;
    return TipoAnotado::Objeto;
}

// PLAN_FFI.md: vocabulario de tipos de una firma "externo". Reutiliza los
// lexemas de mapearNombreTipo cuando el mapeo a C es exacto (numero/cadena/
// logico/nulo) y agrega los que solo tienen sentido en un borde FFI (anchos
// enteros fijos y el puntero opaco) — ver tabla de tipos en PLAN_FFI.md.
bool Parser::mapearNombreTipoFFI(const std::string& s, TipoFFI& out) {
    if (s == "numero")     { out = TipoFFI::Numero;    return true; }
    if (s == "real32")     { out = TipoFFI::Real32;    return true; }
    if (s == "cadena")     { out = TipoFFI::Cadena;    return true; }
    if (s == "logico")     { out = TipoFFI::Logico;    return true; }
    if (s == "nulo")       { out = TipoFFI::Nulo;      return true; }
    if (s == "entero8")    { out = TipoFFI::Entero8;   return true; }
    if (s == "entero16")   { out = TipoFFI::Entero16;  return true; }
    if (s == "entero32")   { out = TipoFFI::Entero32;  return true; }
    if (s == "entero64")   { out = TipoFFI::Entero64;  return true; }
    if (s == "natural8")   { out = TipoFFI::Natural8;  return true; }
    if (s == "natural16")  { out = TipoFFI::Natural16; return true; }
    if (s == "natural32")  { out = TipoFFI::Natural32; return true; }
    if (s == "natural64")  { out = TipoFFI::Natural64; return true; }
    if (s == "puntero")    { out = TipoFFI::Puntero;   return true; }
    return false;
}

std::string Parser::parseNombreTipoCalificado() {
    std::string nombre = actual.lexeme;
    avanzar();
    while (esOperador(".")) {
        avanzar();
        if (actual.type != TokenType::Identificador)
            error("se esperaba un nombre después de '.'");
        nombre += "." + actual.lexeme;
        avanzar();
    }
    return nombre;
}

void Parser::parseTipoAnotado(TipoAnotado& tipo, std::string& tipoClase,
                              std::vector<std::string>& tipoArgs,
                              TipoAnotado& tipoElemento, std::string& tipoElementoClase,
                              bool* esReferencia, bool* esReferenciaConst) {
    std::vector<long long> tamanos;
    parseTipoAnotado(tipo, tipoClase, tipoArgs, tipoElemento, tipoElementoClase, tamanos,
                     esReferencia, esReferenciaConst);
}

void Parser::parseTipoAnotado(TipoAnotado& tipo, std::string& tipoClase,
                              std::vector<std::string>& tipoArgs,
                              TipoAnotado& tipoElemento, std::string& tipoElementoClase,
                              std::vector<long long>& tamanosArreglo,
                              bool* esReferencia, bool* esReferenciaConst) {
    tipo = TipoAnotado::Ninguno;
    tipoClase.clear();
    tipoArgs.clear();
    tipoElemento = TipoAnotado::Ninguno;
    tipoElementoClase.clear();
    tamanosArreglo.clear();
    if (esReferencia) *esReferencia = false;
    if (esReferenciaConst) *esReferenciaConst = false;

    // "const Tipo&" / "constante Tipo&": referencia de solo lectura.
    // "const" sin "&" no tiene sentido como anotación de tipo (const es para
    // declaraciones "const x = ..."), así que se exige '&'.
    bool esConst = false;
    if (actual.type == TokenType::PalabraReservada &&
        (actual.lexeme == "const" || actual.lexeme == "constante")) {
        esConst = true;
        if (esReferenciaConst) *esReferenciaConst = true;
        avanzar();
    }

    if (actual.type != TokenType::Identificador)
        error("se esperaba un tipo válido");
    TipoAnotado base = mapearNombreTipo(actual.lexeme);
    if (base == TipoAnotado::Ninguno)
        error("tipo no reconocido '" + actual.lexeme + "'");

    std::string baseClase;
    if (base == TipoAnotado::Objeto) {
        baseClase = parseNombreTipoCalificado();
    } else {
        avanzar();
    }
    tipoArgs = parseArgsTipoGenericos();

    // "tipo&" o "const tipo&": paso por referencia al estilo C++. Sólo los
    // parámetros de función/fun lo admiten (por eso esReferencia es nulo en
    // variables, campos y tipos de retorno).
    if (esOperador("&")) {
        if (!esReferencia)
            error("el paso por referencia '&' solo se admite en parámetros de función");
        avanzar();
        *esReferencia = true;
    }

    if (esConst && (esReferencia == nullptr || !*esReferencia))
        error("se esperaba '&' tras 'const' en la anotación de tipo");

    if (esDelimitador("[")) {
        std::vector<long long> dims;
        while (esDelimitador("[")) {
            avanzar();
            long long tam = -1;
            if (!esDelimitador("]")) {
                ExprPtr tamExpr = parseExpresion();
                if (auto* ln = dynamic_cast<LitNumero*>(tamExpr.get())) {
                    if (ln->esEntero && ln->valor >= 0) tam = (long long)ln->valor;
                }
            }
            if (!esDelimitador("]"))
                error("se esperaba ']' en declaración de tipo arreglo");
            avanzar();
            dims.push_back(tam);
        }
        tipo = TipoAnotado::Arreglo;
        tamanosArreglo = dims;
        // tipoElemento/tipoElementoClase siempre refieren al elemento hoja/base.
        // tamanosArreglo.size() > 1 indica multidimensional.
        tipoElemento = base;
        tipoElementoClase = baseClase;
        tipoClase.clear();
        tipoArgs.clear();
        return;
    }

    tipo = base;
    tipoClase = baseClase;
}

// --- Genéricos (PLAN_GENERICOS.md) ------------------------------------------

void Parser::cerrarAngulo() {
    if (esOperador(">")) { avanzar(); return; }
    if (esOperador(">=")) {
        // El lexer no distingue '>' de '>=' por contexto: separar el '=' y
        // devolverlo al flujo (p.ej. "p: Pila<numero>=nuevo Pila<numero>()").
        tieneTokenDevuelto_ = true;
        tokenDevuelto_ = Token{TokenType::Operador, "=", actual.line};
        avanzar();
        return;
    }
    error("se esperaba '>' para cerrar la lista de tipos genéricos");
}

std::vector<std::string> Parser::parseArgsTipoGenericos() {
    std::vector<std::string> args;
    if (!esOperador("<")) return args;
    avanzar();  // consume '<'
    for (;;) {
        if (actual.type != TokenType::Identificador)
            error("se esperaba un nombre de tipo dentro de '<...>'");
        args.push_back(parseNombreTipoCalificado());
        if (esDelimitador(",")) { avanzar(); continue; }
        break;
    }
    cerrarAngulo();
    return args;
}

std::vector<ParametroGenerico> Parser::parseParametrosGenericos() {
    std::vector<ParametroGenerico> genericos;
    if (!esOperador("<")) return genericos;
    avanzar();  // consume '<'
    for (;;) {
        if (actual.type != TokenType::Identificador)
            error("se esperaba el nombre de un parámetro genérico");
        ParametroGenerico pg;
        pg.nombre = actual.lexeme;
        pg.linea = actual.line;
        avanzar();
        if (esOperador(":")) {
            avanzar();
            for (;;) {
                if (actual.type != TokenType::Identificador)
                    error("se esperaba el nombre de una restricción genérica (interfaz)");
                pg.bounds.push_back(actual.lexeme);
                avanzar();
                if (esOperador("+")) { avanzar(); continue; }
                break;
            }
        }
        genericos.push_back(std::move(pg));
        if (esDelimitador(",")) { avanzar(); continue; }
        break;
    }
    cerrarAngulo();
    return genericos;
}

void Parser::parseClausulaDonde(std::vector<ParametroGenerico>& genericos) {
    if (!esReservada("donde")) return;
    avanzar();
    for (;;) {
        if (actual.type != TokenType::Identificador)
            error("se esperaba un nombre de parámetro genérico después de 'donde'");
        std::string nombre = actual.lexeme;
        avanzar();
        esperarOperador(":");
        std::vector<std::string> bounds;
        for (;;) {
            if (actual.type != TokenType::Identificador)
                error("se esperaba el nombre de una restricción genérica (interfaz)");
            bounds.push_back(actual.lexeme);
            avanzar();
            if (esOperador("+")) { avanzar(); continue; }
            break;
        }
        ParametroGenerico* pg = nullptr;
        for (auto& g : genericos)
            if (g.nombre == nombre) { pg = &g; break; }
        if (!pg)
            error("'" + nombre + "' no fue declarado como parámetro genérico en '<...>'");
        for (auto& b : bounds) pg->bounds.push_back(b);
        if (esDelimitador(",")) { avanzar(); continue; }
        break;
    }
}

bool Parser::esEOF() const {
    return actual.type == TokenType::FinDeArchivo;
}

bool Parser::esFinDeLinea() const {
    return actual.type == TokenType::FinDeLinea;
}

bool Parser::esOperador(const std::string& s) const {
    return actual.type == TokenType::Operador && actual.lexeme == s;
}

bool Parser::esDelimitador(const std::string& s) const {
    return actual.type == TokenType::Delimitador && actual.lexeme == s;
}

bool Parser::esReservada(const std::string& s) const {
    return actual.type == TokenType::PalabraReservada && actual.lexeme == s;
}

bool Parser::esAlgunaReservada(std::initializer_list<const char*> palabras) const {
    if (actual.type != TokenType::PalabraReservada)
        return false;
    for (const char* p : palabras)
        if (actual.lexeme == p)
            return true;
    return false;
}

bool Parser::esTerminadorBloque() const {
    return esAlgunaReservada({"fin", "sino", "osi", "caso", "defecto", "otro", "hasta"});
}

void Parser::esperarOperador(const std::string& s) {
    if (esOperador(s)) { avanzar(); return; }
    error("se esperaba el operador '" + s + "'");
}

void Parser::esperarDelimitador(const std::string& s) {
    if (esDelimitador(s)) { avanzar(); return; }
    error("se esperaba '" + s + "'");
}

void Parser::esperarReservada(const std::string& s) {
    if (esReservada(s)) { avanzar(); return; }
    error("se esperaba '" + s + "'");
}

void Parser::saltarNuevasLineas() {
    while (esFinDeLinea())
        avanzar();
}

void Parser::consumirFinDeSentencia() {
    if (esFinDeLinea()) { avanzar(); return; }
    if (esEOF() || esTerminadorBloque() || esDelimitador(")") || esDelimitador(";"))
        return;
    error("se esperaba un salto de línea para terminar la sentencia (se encontró '" +
          actual.lexeme + "')");
}

void Parser::error(const std::string& mensaje) const {
    errorEnFinDeArchivo_ = esEOF();
    if (!errorEnFinDeArchivo_ && esFinDeLinea()) {
        // REPL (D6): un error sobre el último salto de línea de la entrada
        // puede resolverse escribiendo más líneas. A mitad de la entrada un
        // error sobre FinDeLinea sigue siendo un error normal.
        const Token siguiente =
            tieneTokenDevuelto_ ? tokenDevuelto_ : lexer.verSiguiente();
        errorEnFinDeArchivo_ = siguiente.type == TokenType::FinDeArchivo;
    }
    throw ErrorSintaxis{mensaje, actual.line};
}

// ---------------------------------------------------------------------------
// Punto de entrada
// ---------------------------------------------------------------------------
std::unique_ptr<Programa> Parser::parse() {
    try {
        return parsePrograma();
    } catch (const ErrorSintaxis& e) {
        std::cerr << "Error de sintaxis en línea " << e.linea << ": " << e.mensaje
                  << std::endl;
        return nullptr;
    }
}

Parser::ResultadoParseo Parser::parseParaRepl() {
    ResultadoParseo resultado;
    errorEnFinDeArchivo_ = false;
    try {
        resultado.programa = parsePrograma();
    } catch (const ErrorSintaxis& e) {
        resultado.mensaje = e.mensaje;
        resultado.linea = e.linea;
        // D6: error sobre EOF = la celda puede completarse con más líneas.
        resultado.incompleto = errorEnFinDeArchivo_;
    }
    if (lexer.entradaIncompleta()) {
        // Cadena o comentario multilínea sin cerrar: el lexer no lanza, pero
        // la celda también se completa agregando líneas.
        resultado.incompleto = true;
        resultado.programa.reset();
    }
    return resultado;
}

std::unique_ptr<Programa> Parser::parsePrograma() {
    auto prog = std::make_unique<Programa>();
    saltarNuevasLineas();
    while (!esEOF()) {
        prog->sentencias.push_back(parseSentencia());
        saltarNuevasLineas();
    }
    return prog;
}

// ---------------------------------------------------------------------------
// Sentencias
// ---------------------------------------------------------------------------
SentPtr Parser::parseSentencia() {
    if (actual.type == TokenType::PalabraReservada) {
        const std::string& p = actual.lexeme;
        if (p == "si")       return parseSi();
        if (p == "elegir")   return parseElegir();
        if (p == "desde")    return parseDesde();
        if (p == "para")     return parsePara();
        if (p == "mientras") return parseMientras();
        if (p == "repetir")  return parseRepetir();
        if (p == "funcion" || p == "fun")                 return parseFuncion();
        if (p == "regresar" || p == "retornar" || p == "ret" || p == "retorno") return parseRetornar();
        if (p == "incluir") return parseIncluir();
        if (p == "var" || p == "variable")   return parseVar();
        if (p == "const" || p == "constante") return parseConst();
        if (p == "global")  return parseGlobal();
        if (p == "exportar") return parseExportar();
        if (p == "importar") return parseImportar();
        if (p == "externo")  return parseExterno();
        if (p == "inseguro") return parseInseguro();
        if (p == "hilo")     return parseHilo();
        if (p == "esperar")  return parseEsperar();
        if (p == "bloquear") return parseBloquear();
        if (p == "lanzar")   return parseLanzar();
        if (p == "intentar") return parseIntentarAtrapar();
        if (p == "macro")    return parseMacro();
        if (p == "romper") {
            int l = actual.line;
            avanzar();
            consumirFinDeSentencia();
            auto r = std::make_unique<Romper>();
            r->linea = l;
            return r;
        }
        if (p == "continuar") {
            int l = actual.line;
            avanzar();
            consumirFinDeSentencia();
            auto r = std::make_unique<Continuar>();
            r->linea = l;
            return r;
        }
        if (p == "ir_a" || p == "ir") {
            int l = actual.line;
            avanzar(); // consume ir_a/ir
            if (actual.type != TokenType::Identificador)
                error("se esperaba el nombre de una etiqueta después de 'ir_a' (o 'ir')");
            auto n = std::make_unique<IrA>();
            n->linea = l;
            n->nombre = actual.lexeme;
            avanzar();
            consumirFinDeSentencia();
            return n;
        }
        // nuevo: declaraciones de tipos POO
        if (p == "clase")    return parseClase();
        if (p == "estructura") return parseEstructura();
        if (p == "interfaz")  return parseInterfaz();
        if (p == "enum")     return parseEnum();
        if (p == "abstracto") {
            // lookahead: abstracto clase ...
            avanzar();
            if (!esReservada("clase"))
                error("se esperaba 'clase' después de 'abstracto'");
            return parseClase(true);
        }
        if (p == "base") {
            return parseLlamadaBase();
        }
        // Expresiones válidas como sentencia: nuevos tipos, instancias y literales.
        if (p == "nuevo" || p == "este" || p == "cierto" || p == "verdadero" ||
            p == "falso" || p == "nulo")
            return parseSentenciaSimple();

        error("palabra reservada inesperada '" + p + "'");
    }
    return parseSentenciaSimple();
}

SentPtr Parser::parseAsignacionOExpr() {
    int l = actual.line;

    // Etiqueta de goto:  nombre:
    // Solo se reconoce cuando ':' queda al final de la sentencia/línea
    // (estilo C++: "inicio:"). Así no se confunde con anotaciones tipadas
    // (x: numero = 5 / x: MiClase = ...) ni con otros usos de ':'.
    if (actual.type == TokenType::Identificador) {
        Token tk = actual;
        Lexer::Posicion pos = lexer.guardar();
        Token guardadoActual = actual;
        bool guardadoTiene = tieneTokenDevuelto_;
        Token guardadoDev = tokenDevuelto_;
        avanzar(); // consume identificador
        if (esOperador(":")) {
            avanzar(); // consume ':'
            if (esFinDeLinea() || esEOF() || esReservada("fin") ||
                esReservada("sino") || esReservada("osi") || esReservada("caso") ||
                esReservada("defecto") || esReservada("otro") || esReservada("hasta")) {
                auto et = std::make_unique<Etiqueta>();
                et->linea = tk.line;
                et->nombre = tk.lexeme;
                // fin de sentencia lo consume parseSentenciaSimple
                return et;
            }
        }
        lexer.restaurar(pos);
        tieneTokenDevuelto_ = guardadoTiene;
        tokenDevuelto_ = guardadoDev;
        actual = guardadoActual;
    }

    // Declaración C#-style: "tipo[] nombre = ..." / "Tipo[] nombre = ..."
    if (actual.type == TokenType::Identificador) {
        auto posLexer = lexer.guardar();
        Token guardadoActual = actual;
        bool guardadoTiene = tieneTokenDevuelto_;
        Token guardadoDev = tokenDevuelto_;
        TipoAnotado tipoBaseLook = mapearNombreTipo(actual.lexeme);
        std::string nombreTipo0 = actual.lexeme;
        avanzar();
        parseArgsTipoGenericos();
        bool esDeclArreglo = false;
        std::vector<long long> dimsLook;
        while (esDelimitador("[")) {
            avanzar(); // '['
            long long tam = -1;
            if (!esDelimitador("]")) {
                ExprPtr tamExpr = parseExpresion();
                if (auto* ln = dynamic_cast<LitNumero*>(tamExpr.get())) {
                    if (ln->esEntero && ln->valor >= 0) tam = (long long)ln->valor;
                }
            }
            if (!esDelimitador("]")) break;
            avanzar(); // ']'
            dimsLook.push_back(tam);
        }
        if (!dimsLook.empty() && actual.type == TokenType::Identificador) {
            Token nombreVar = actual;
            avanzar();
            if (esOperador("=")) {
                esDeclArreglo = true;
                TipoAnotado tipoEl = tipoBaseLook;
                std::string tipoElClase;
                if (tipoEl == TipoAnotado::Objeto) tipoElClase = nombreTipo0;
                esperarOperador("=");
                std::vector<ExprPtr> valores;
                if (esDelimitador("{")) {
                    avanzar();
                    auto lista = std::make_unique<ListaLiteral>();
                    saltarNuevasLineas();
                    if (!esDelimitador("}")) {
                        for (;;) {
                            lista->elementos.push_back(parseExpresion());
                            saltarNuevasLineas();
                            if (esDelimitador(",")) { avanzar(); saltarNuevasLineas(); continue; }
                            break;
                        }
                    }
                    esperarDelimitador("}");
                    valores.push_back(std::move(lista));
                } else {
                    valores = parseListaExpresiones();
                }
                auto id = std::make_unique<Identificador>();
                id->nombre = nombreVar.lexeme;
                id->linea = nombreVar.line;
                auto a = std::make_unique<Asignacion>();
                a->linea = l;
                a->destinos.push_back(std::move(id));
                a->valores = std::move(valores);
                a->tiposDestino.push_back(TipoAnotado::Arreglo);
                a->tiposElementoDestino.push_back(tipoEl);
                a->tiposElementoClaseDestino.push_back(tipoElClase);
                a->tamanosDestinoArreglo.push_back(dimsLook);
                return a;
            }
        }
        if (!esDeclArreglo) {
            lexer.restaurar(posLexer);
            tieneTokenDevuelto_ = guardadoTiene;
            tokenDevuelto_ = guardadoDev;
            actual = guardadoActual;
        }
    }

    // Detección de anotación de tipo: "identificador : tipo = valor"
    // Solo se intenta cuando la sentencia comienza con un identificador simple.
    if (actual.type == TokenType::Identificador) {
        Token tk = actual;
        avanzar();  // actual = token siguiente al identificador
        if (esOperador(":")) {
            avanzar();  // consume ":"
            TipoAnotado tipo = TipoAnotado::Ninguno;
            if (actual.type == TokenType::Identificador)
                tipo = mapearNombreTipo(actual.lexeme);
            if (tipo != TipoAnotado::Ninguno) {
                TipoAnotado tipoBase = TipoAnotado::Ninguno;
                std::string tipoClase;
                std::vector<std::string> tipoArgs;
                TipoAnotado tipoEl = TipoAnotado::Ninguno;
                std::string tipoElClase;
                std::vector<long long> tamanosTipo;
                parseTipoAnotado(tipoBase, tipoClase, tipoArgs, tipoEl, tipoElClase, tamanosTipo);

                esperarOperador("=");
                std::vector<ExprPtr> valores;
                if (tipoBase == TipoAnotado::Arreglo && esDelimitador("{")) {
                    avanzar();
                    auto lista = std::make_unique<ListaLiteral>();
                    saltarNuevasLineas();
                    if (!esDelimitador("}")) {
                        for (;;) {
                            lista->elementos.push_back(parseExpresion());
                            saltarNuevasLineas();
                            if (esDelimitador(",")) { avanzar(); saltarNuevasLineas(); continue; }
                            break;
                        }
                    }
                    esperarDelimitador("}");
                    valores.push_back(std::move(lista));
                } else {
                    valores = parseListaExpresiones();
                }
                auto id = std::make_unique<Identificador>();
                id->nombre = tk.lexeme;
                id->linea  = tk.line;
                auto a = std::make_unique<Asignacion>();
                a->linea = l;
                a->destinos.push_back(std::move(id));
                a->valores = std::move(valores);
                a->tiposDestino.push_back(tipoBase);
                a->tiposElementoDestino.push_back(tipoEl);
                a->tiposElementoClaseDestino.push_back(tipoElClase);
                a->tamanosDestinoArreglo.push_back(tamanosTipo);
                return a;
            }
            // ":" existe pero lo que sigue no es un tipo válido.
            error("se esperaba un tipo válido después de ':' "
                  "(numero, cadena, logico, lista, dic, nulo)");
        }
        // No hay ":". Devolver el identificador al flujo normal.
        tieneTokenDevuelto_ = true;
        tokenDevuelto_ = actual;
        actual = tk;
    }

    std::vector<ExprPtr> izqs = parseListaExpresiones();

    if (esOperador("=")) {
        avanzar();
        std::vector<ExprPtr> ders = parseListaExpresiones();
        auto a = std::make_unique<Asignacion>();
        a->linea = l;
        a->destinos = std::move(izqs);
        a->valores = std::move(ders);
        // tiposDestino vacío == sin anotaciones (retrocompatible)
        return a;
    }

    if (izqs.size() != 1)
        error("se esperaba '=' en una asignación múltiple");

    auto e = std::make_unique<ExprSentencia>();
    e->linea = l;
    e->expr = std::move(izqs[0]);
    return e;
}

SentPtr Parser::parseSentenciaSimple() {
    SentPtr s = parseAsignacionOExpr();
    consumirFinDeSentencia();
    return s;
}

ListaSent Parser::parseBloque(std::initializer_list<const char*> terminadores) {
    ListaSent cuerpo;
    saltarNuevasLineas();
    while (!esEOF() && !esAlgunaReservada(terminadores)) {
        cuerpo.push_back(parseSentencia());
        saltarNuevasLineas();
    }
    return cuerpo;
}

SentPtr Parser::parseSi() {
    int l = actual.line;
    avanzar();  // si
    auto nodo = std::make_unique<Si>();
    nodo->linea = l;
    nodo->condicion = parseExpresion();
    nodo->entonces = parseBloque({"sino", "osi", "fin"});

    while (esReservada("osi")) {
        avanzar();
        RamaOsi rama;
        rama.condicion = parseExpresion();
        rama.cuerpo = parseBloque({"sino", "osi", "fin"});
        nodo->osis.push_back(std::move(rama));
    }

    if (esReservada("sino")) {
        avanzar();
        nodo->sino = parseBloque({"fin"});
        nodo->tieneSino = true;
    }

    esperarReservada("fin");
    return nodo;
}

SentPtr Parser::parseElegir() {
    int l = actual.line;
    avanzar();  // elegir
    auto nodo = std::make_unique<Elegir>();
    nodo->linea = l;
    nodo->opcion = parseExpresion();  // los paréntesis se parsean como agrupación
    saltarNuevasLineas();

    while (esReservada("caso")) {
        avanzar();
        CasoElegir caso;
        // Un caso puede tener uno o varios valores separados por coma:
        //   caso 'A':
        //   caso 'B', 'C':
        caso.valores.push_back(parseExpresion());
        while (esDelimitador(",")) {
            avanzar();
            caso.valores.push_back(parseExpresion());
        }
        esperarOperador(":");
        caso.cuerpo = parseBloque({"caso", "defecto", "otro", "fin"});
        nodo->casos.push_back(std::move(caso));
    }

    if (esReservada("defecto") || esReservada("otro")) {
        avanzar();
        esperarOperador(":");
        nodo->defecto = parseBloque({"fin"});
        nodo->tieneDefecto = true;
    }

    esperarReservada("fin");
    return nodo;
}

SentPtr Parser::parseDesde() {
    int l = actual.line;
    avanzar();  // desde
    esperarDelimitador("(");
    auto nodo = std::make_unique<Desde>();
    nodo->linea = l;
    nodo->inicio = parseAsignacionOExpr();
    esperarDelimitador(";");
    nodo->condicion = parseExpresion();
    esperarDelimitador(";");
    nodo->incremento = parseAsignacionOExpr();
    esperarDelimitador(")");
    nodo->cuerpo = parseBloque({"fin"});
    esperarReservada("fin");
    return nodo;
}

SentPtr Parser::parsePara() {
    int l = actual.line;
    avanzar();  // para
    if (actual.type != TokenType::Identificador)
        error("se esperaba el nombre de la variable después de 'para'");

    auto nodo = std::make_unique<Para>();
    nodo->linea = l;
    nodo->variable = actual.lexeme;
    avanzar();
    esperarReservada("en");
    nodo->iterable = parseExpresion();
    nodo->cuerpo = parseBloque({"fin"});
    esperarReservada("fin");
    return nodo;
}

SentPtr Parser::parseMientras() {
    int l = actual.line;
    avanzar();  // mientras
    auto nodo = std::make_unique<Mientras>();
    nodo->linea = l;
    nodo->condicion = parseExpresion();
    nodo->cuerpo = parseBloque({"fin"});
    esperarReservada("fin");
    return nodo;
}

SentPtr Parser::parseRepetir() {
    int l = actual.line;
    avanzar();  // repetir
    auto nodo = std::make_unique<Repetir>();
    nodo->linea = l;
    nodo->cuerpo = parseBloque({"hasta"});
    esperarReservada("hasta");
    nodo->condicionHasta = parseExpresion();
    consumirFinDeSentencia();
    return nodo;
}

SentPtr Parser::parseFuncion() {
    int l = actual.line;
    avanzar();  // funcion / fun
    // PLAN_FFI.md: "funcion inseguro nombre(...)" habilita, dentro del
    // cuerpo, llamar funciones "externo" sin necesidad de envolverlas en un
    // bloque "inseguro" aparte (análogo a "unsafe fn" en Rust).
    bool esInsegura = false;
    if (esReservada("inseguro")) {
        esInsegura = true;
        avanzar();
    }
    bool esGlobal = false;
    if (esReservada("global")) {
        esGlobal = true;
        avanzar();
    }
    if (actual.type != TokenType::Identificador)
        error("se esperaba el nombre de la función");
    auto nodo = std::make_unique<FuncionDef>();
    nodo->linea = l;
    nodo->inseguro = esInsegura;
    nodo->esGlobal = esGlobal;
    nodo->nombre = actual.lexeme;
    avanzar();
    nodo->genericos = parseParametrosGenericos();

    esperarDelimitador("(");
    if (!esDelimitador(")")) {
        for (;;) {
            if (esOperador("...")) {
                nodo->variadico = true;
                avanzar();
                break;  // el variádico debe ser el último parámetro
            }
            if (actual.type != TokenType::Identificador)
                error("se esperaba el nombre de un parámetro");
            ParamFuncion param;
            param.nombre = actual.lexeme;
            avanzar();
            if (esOperador("?")) {
                param.opcional = true;
                avanzar();
            }
            if (esOperador(":")) {
                avanzar();
                parseTipoAnotado(param.tipo, param.tipoClase, param.tipoArgs,
                                 param.tipoElemento, param.tipoElementoClase,
                                 param.tamanosArreglo,
                                 &param.esReferencia, &param.esReferenciaConst);
            }
            if (esOperador("=")) {
                avanzar();
                param.valorDefecto = parseExpresion();
            }
            nodo->parametros.push_back(std::move(param));
            if (esDelimitador(",")) { avanzar(); continue; }
            break;
        }
    }
    esperarDelimitador(")");

    // Tipo de retorno opcional: ": tipo"
    if (esOperador(":")) {
        avanzar();
        if (actual.type != TokenType::Identificador)
            error("se esperaba un tipo de retorno válido");
        parseTipoAnotado(nodo->tipoRetorno, nodo->tipoRetornoClase, nodo->tipoRetornoArgs,
                         nodo->tipoRetornoElemento, nodo->tipoRetornoElementoClase, nodo->tamanosRetornoArreglo);
    }
    parseClausulaDonde(nodo->genericos);

    nodo->cuerpo = parseBloque({"fin"});
    esperarReservada("fin");
    return nodo;
}

// fun (p0, p1, ...) ... fin   como EXPRESIÓN (sin nombre).
// Devuelve un FuncionAnonima cuyo valor es un LatValor de tipo LAT_FUNCION.
ExprPtr Parser::parseFuncionAnonima() {
    int l = actual.line;
    avanzar();  // fun / funcion
    auto nodo = std::make_unique<FuncionAnonima>();
    nodo->linea = l;

    esperarDelimitador("(");
    if (!esDelimitador(")")) {
        for (;;) {
            if (esOperador("...")) {
                nodo->variadico = true;
                avanzar();
                break;  // el variádico debe ser el último parámetro
            }
            if (actual.type != TokenType::Identificador)
                error("se esperaba el nombre de un parámetro");
            ParamFuncion param;
            param.nombre = actual.lexeme;
            avanzar();
            // Parámetro opcional estilo TypeScript: `nombre?: tipo`. Se
            // enlaza a `nulo` cuando el llamador omite el argumento.
            if (esOperador("?")) {
                param.opcional = true;
                avanzar();
            }
            if (esOperador(":")) {
                avanzar();
                parseTipoAnotado(param.tipo, param.tipoClase, param.tipoArgs,
                                 param.tipoElemento, param.tipoElementoClase, param.tamanosArreglo,
                                 &param.esReferencia, &param.esReferenciaConst);
            }
            if (esOperador("=")) {
                avanzar();
                param.valorDefecto = parseExpresion();
            }
            nodo->parametros.push_back(std::move(param));
            if (esDelimitador(",")) { avanzar(); continue; }
            break;
        }
    }
    esperarDelimitador(")");

    nodo->cuerpo = parseBloque({"fin"});
    esperarReservada("fin");
    return nodo;
}

SentPtr Parser::parseRetornar() {
    int l = actual.line;
    avanzar();  // regresar / retornar / ret / retorno
    auto nodo = std::make_unique<Retornar>();
    nodo->linea = l;
    if (!esFinDeLinea() && !esEOF() && !esTerminadorBloque()) {
        // Uno o más valores de retorno separados por coma (estilo Go).
        for (;;) {
            nodo->valores.push_back(parseExpresion());
            if (esDelimitador(",")) {
                avanzar();
                if (esFinDeLinea() || esEOF() || esTerminadorBloque())
                    error("se esperaba una expresión después de ',' en 'retornar'");
                continue;
            }
            break;
        }
    }
    consumirFinDeSentencia();
    return nodo;
}

SentPtr Parser::parseIncluir() {
    int l = actual.line;
    avanzar();  // incluir
    if (actual.type != TokenType::Cadena)
        error("se esperaba el nombre del módulo o ruta entre comillas después de 'incluir'");
    auto nodo = std::make_unique<Incluir>();
    nodo->linea = l;
    nodo->modulo = actual.lexeme;
    avanzar();
    consumirFinDeSentencia();
    return nodo;
}

SentPtr Parser::parseVar() {
    int l = actual.line;
    avanzar();  // consume "var"
    auto s = parseAsignacionOExpr();
    if (auto* a = dynamic_cast<Asignacion*>(s.get())) {
        a->esVar = true;
        a->esConst = false;
        consumirFinDeSentencia();
        return s;
    } else if (auto* es = dynamic_cast<ExprSentencia*>(s.get())) {
        if (auto* id = dynamic_cast<Identificador*>(es->expr.get())) {
            auto a = std::make_unique<Asignacion>();
            a->linea = es->linea;
            
            auto destId = std::make_unique<Identificador>();
            destId->linea = id->linea;
            destId->nombre = id->nombre;
            a->destinos.push_back(std::move(destId));
            
            auto nullVal = std::make_unique<LitNulo>();
            nullVal->linea = id->linea;
            a->valores.push_back(std::move(nullVal));
            
            a->esVar = true;
            a->esConst = false;
            consumirFinDeSentencia();
            return a;
        }
    }
    error("se esperaba una declaración de variable o asignación válida después de 'var'");
}

// global nombre = valor    (ver PLAN_MODULOS.md, "no existe 'global' ... no se
// implementó nunca" -- esta es la implementación real). Solo válida a nivel
// superior del módulo; AnalizadorSemantico rechaza su uso dentro de una
// función/método (ver profundidadFuncion en analizador_semantico.cpp).
SentPtr Parser::parseGlobal() {
    avanzar();  // consume "global"
    if (esReservada("fun") || esReservada("funcion")) {
        auto s = parseFuncion();
        if (auto* f = dynamic_cast<FuncionDef*>(s.get()))
            f->esGlobal = true;
        return s;
    }

    auto s = parseAsignacionOExpr();
    if (auto* a = dynamic_cast<Asignacion*>(s.get())) {
        a->esGlobal = true;
        consumirFinDeSentencia();
        return s;
    } else if (auto* es = dynamic_cast<ExprSentencia*>(s.get())) {
        if (auto* id = dynamic_cast<Identificador*>(es->expr.get())) {
            auto a = std::make_unique<Asignacion>();
            a->linea = es->linea;

            auto destId = std::make_unique<Identificador>();
            destId->linea = id->linea;
            destId->nombre = id->nombre;
            a->destinos.push_back(std::move(destId));

            auto nullVal = std::make_unique<LitNulo>();
            nullVal->linea = id->linea;
            a->valores.push_back(std::move(nullVal));

            a->esGlobal = true;
            consumirFinDeSentencia();
            return a;
        }
    }
    error("se esperaba una declaración de variable o una función válida después de 'global'");
}

SentPtr Parser::parseConst() {
    int l = actual.line;
    avanzar();  // consume "const"
    auto s = parseAsignacionOExpr();
    if (auto* a = dynamic_cast<Asignacion*>(s.get())) {
        if (a->valores.empty()) {
            error("las constantes deben estar inicializadas");
        }
        a->esVar = false;
        a->esConst = true;
        consumirFinDeSentencia();
        return s;
    }
    error("se esperaba una asignación válida para la constante después de 'const'");
}

// ---------------------------------------------------------------------------
// Módulos (PLAN_MODULOS.md): exportar / importar
// ---------------------------------------------------------------------------

SentPtr Parser::parseImportar() {
    int l = actual.line;
    avanzar();  // consume "importar"

    auto nodo = std::make_unique<ImportarDecl>();
    nodo->linea = l;

    if (esDelimitador("{")) {
        nodo->tipo = TipoImportar::Nombrado;
        avanzar();  // "{"
        saltarNuevasLineas();
        if (!esDelimitador("}")) {
            for (;;) {
                saltarNuevasLineas();
                if (actual.type != TokenType::Identificador)
                    error("se esperaba un nombre exportado dentro de '{ }'");
                NombreImportado ni;
                ni.origen = actual.lexeme;
                avanzar();
                if (esReservada("como")) {
                    avanzar();
                    if (actual.type != TokenType::Identificador)
                        error("se esperaba un alias después de 'como'");
                    ni.alias = actual.lexeme;
                    avanzar();
                } else {
                    ni.alias = ni.origen;
                }
                nodo->nombres.push_back(std::move(ni));
                saltarNuevasLineas();
                if (esDelimitador(",")) { avanzar(); continue; }
                break;
            }
        }
        saltarNuevasLineas();
        esperarDelimitador("}");
    } else if (esOperador("*")) {
        nodo->tipo = TipoImportar::Espacio;
        avanzar();  // "*"
        esperarReservada("como");
        if (actual.type != TokenType::Identificador)
            error("se esperaba un nombre después de 'como'");
        nodo->aliasEspacio = actual.lexeme;
        avanzar();
    } else if (actual.type == TokenType::Identificador) {
        nodo->tipo = TipoImportar::PorDefecto;
        nodo->nombreLocal = actual.lexeme;
        avanzar();
    } else {
        error("se esperaba '{', '*' o un nombre después de 'importar'");
    }

    esperarReservada("desde");
    if (actual.type != TokenType::Cadena)
        error("se esperaba la ruta del módulo entre comillas después de 'desde'");
    nodo->ruta = actual.lexeme;
    avanzar();
    consumirFinDeSentencia();
    return nodo;
}

SentPtr Parser::parseExportar() {
    int l = actual.line;
    avanzar();  // consume "exportar"

    // Re-export (barril): exportar { a, b como c } desde "ruta"
    if (esDelimitador("{")) {
        auto nodo = std::make_unique<ExportarDesde>();
        nodo->linea = l;
        avanzar();  // "{"
        saltarNuevasLineas();
        if (!esDelimitador("}")) {
            for (;;) {
                saltarNuevasLineas();
                if (actual.type != TokenType::Identificador)
                    error("se esperaba un nombre exportado dentro de '{ }'");
                NombreImportado ni;
                ni.origen = actual.lexeme;
                avanzar();
                if (esReservada("como")) {
                    avanzar();
                    if (actual.type != TokenType::Identificador)
                        error("se esperaba un alias después de 'como'");
                    ni.alias = actual.lexeme;
                    avanzar();
                } else {
                    ni.alias = ni.origen;
                }
                nodo->nombres.push_back(std::move(ni));
                saltarNuevasLineas();
                if (esDelimitador(",")) { avanzar(); continue; }
                break;
            }
        }
        saltarNuevasLineas();
        esperarDelimitador("}");
        esperarReservada("desde");
        if (actual.type != TokenType::Cadena)
            error("se esperaba la ruta del módulo entre comillas después de 'desde'");
        nodo->ruta = actual.lexeme;
        avanzar();
        consumirFinDeSentencia();
        return nodo;
    }

    // "exportar por defecto ...": "por" no es palabra reservada (solo tiene
    // sentido aquí), así que llega como Identificador de lexema "por".
    bool esDefecto = false;
    if (actual.type == TokenType::Identificador && actual.lexeme == "por") {
        avanzar();  // "por"
        esperarReservada("defecto");
        esDefecto = true;
    }

    if (esReservada("funcion") || esReservada("fun")) {
        SentPtr s = parseFuncion();
        auto* f = static_cast<FuncionDef*>(s.get());
        f->exportado = true;
        f->esDefecto = esDefecto;
        return s;
    }
    if (esReservada("abstracto")) {
        avanzar();
        if (!esReservada("clase"))
            error("se esperaba 'clase' después de 'abstracto'");
        SentPtr s = parseClase(true);
        auto* c = static_cast<ClaseDef*>(s.get());
        c->exportado = true;
        c->esDefecto = esDefecto;
        return s;
    }
    if (esReservada("clase")) {
        SentPtr s = parseClase();
        auto* c = static_cast<ClaseDef*>(s.get());
        c->exportado = true;
        c->esDefecto = esDefecto;
        return s;
    }
    if (esReservada("estructura")) {
        if (esDefecto) error("'exportar por defecto' no admite 'estructura'");
        SentPtr s = parseEstructura();
        auto* e = static_cast<EstructuraDef*>(s.get());
        e->exportado = true;
        return s;
    }
    if (esReservada("interfaz")) {
        if (esDefecto) error("'exportar por defecto' no admite 'interfaz'");
        SentPtr s = parseInterfaz();
        auto* i = static_cast<InterfazDef*>(s.get());
        i->exportado = true;
        return s;
    }
    if (esReservada("var") || esReservada("variable")) {
        if (esDefecto) error("'exportar por defecto' no admite 'var'");
        SentPtr s = parseVar();
        auto* a = static_cast<Asignacion*>(s.get());
        a->exportado = true;
        return s;
    }
    if (esReservada("const") || esReservada("constante")) {
        if (esDefecto) error("'exportar por defecto' no admite 'const'");
        SentPtr s = parseConst();
        auto* a = static_cast<Asignacion*>(s.get());
        a->exportado = true;
        return s;
    }

    if (esDefecto) {
        // exportar por defecto <expresión>  (p.ej. un literal de diccionario)
        int le = actual.line;
        ExprPtr valor = parseExpresion();
        consumirFinDeSentencia();
        auto a = std::make_unique<Asignacion>();
        a->linea = le;
        auto id = std::make_unique<Identificador>();
        id->linea = le;
        id->nombre = "__defecto__";
        a->destinos.push_back(std::move(id));
        a->valores.push_back(std::move(valor));
        a->esConst = true;
        a->exportado = true;
        a->esDefecto = true;
        return a;
    }

    // exportar <identificador> = <valor>   (asignación simple de nivel superior)
    SentPtr s = parseSentenciaSimple();
    auto* a = dynamic_cast<Asignacion*>(s.get());
    if (!a)
        error("se esperaba una declaración exportable (funcion, clase, estructura, "
              "interfaz, var, const o asignación) después de 'exportar'");
    a->exportado = true;
    return s;
}

// externo [enlazar "biblioteca"]
//     funcion nombre(param0: TipoFFI, ...): TipoFFI
//     ...
// fin
// Ver PLAN_FFI.md, "Sintaxis propuesta". Solo declara firmas (sin cuerpo);
// el análisis semántico/codegen de las llamadas llega en F4/F5/F6.
SentPtr Parser::parseExterno() {
    int l = actual.line;
    avanzar();  // consume "externo"

    auto nodo = std::make_unique<ExternoBloque>();
    nodo->linea = l;

    if (esReservada("enlazar")) {
        avanzar();
        if (actual.type != TokenType::Cadena)
            error("se esperaba el nombre de la biblioteca entre comillas después de 'enlazar'");
        nodo->enlazar = actual.lexeme;
        avanzar();
    }
    consumirFinDeSentencia();

    saltarNuevasLineas();
    while (!esEOF() && !esReservada("fin")) {
        nodo->funciones.push_back(parseFuncionExterna());
        saltarNuevasLineas();
    }
    esperarReservada("fin");
    return nodo;
}

// Una firma dentro de un bloque "externo": funcion nombre(a: TipoFFI, ...): TipoFFI
FuncionExterna Parser::parseFuncionExterna() {
    if (!esReservada("funcion") && !esReservada("fun"))
        error("se esperaba 'funcion' dentro de un bloque 'externo'");
    int l = actual.line;
    avanzar();  // funcion / fun

    if (actual.type != TokenType::Identificador)
        error("se esperaba el nombre de la función externa");
    FuncionExterna f;
    f.linea = l;
    f.nombre = actual.lexeme;
    avanzar();

    esperarDelimitador("(");
    if (!esDelimitador(")")) {
        for (;;) {
            if (actual.type != TokenType::Identificador)
                error("se esperaba el nombre de un parámetro");
            ParamFFI p;
            p.linea = actual.line;
            p.nombre = actual.lexeme;
            avanzar();
            esperarOperador(":");  // el tipo FFI de un parámetro no es opcional
            if (actual.type != TokenType::Identificador)
                error("se esperaba un tipo FFI después de ':'");
            if (!mapearNombreTipoFFI(actual.lexeme, p.tipo))
                error("tipo FFI desconocido: '" + actual.lexeme + "'");
            avanzar();
            f.parametros.push_back(std::move(p));
            if (esDelimitador(",")) { avanzar(); continue; }
            break;
        }
    }
    esperarDelimitador(")");

    // Tipo de retorno opcional: ": TipoFFI"; sin él, TipoFFI::Nulo (void).
    if (esOperador(":")) {
        avanzar();
        if (actual.type != TokenType::Identificador)
            error("se esperaba un tipo de retorno FFI válido");
        if (!mapearNombreTipoFFI(actual.lexeme, f.tipoRetorno))
            error("tipo FFI desconocido: '" + actual.lexeme + "'");
        avanzar();
    }
    consumirFinDeSentencia();
    return f;
}

// inseguro ... fin
// Ver PLAN_FFI.md, Decisión de diseño 5 (análogo a "unsafe { }" en Rust).
SentPtr Parser::parseInseguro() {
    int l = actual.line;
    avanzar();  // consume "inseguro"
    auto nodo = std::make_unique<InseguroBloque>();
    nodo->linea = l;
    nodo->cuerpo = parseBloque({"fin"});
    esperarReservada("fin");
    return nodo;
}

// ---------------------------------------------------------------------------
// Hilos al estilo de C# (PLAN_HILOS.md)
// ---------------------------------------------------------------------------

// hilo nombre(p0, p1, ...) ... fin
// `nombre` identifica la variable que recibe el manejar del hilo; los
// parámetros son locales del cuerpo y se inicializan con las expresiones
// evaluadas en el creador (semántica de "captura por valor" de C#).
SentPtr Parser::parseHilo() {
    int l = actual.line;
    avanzar();  // consume "hilo"
    if (actual.type != TokenType::Identificador)
        error("se esperaba el nombre de la variable de hilo después de 'hilo'");

    auto nodo = std::make_unique<HiloDef>();
    nodo->linea = l;
    nodo->nombre = actual.lexeme;
    avanzar();

    auto fn = std::make_unique<FuncionAnonima>();
    fn->linea = l;
    if (esDelimitador("(")) {
        avanzar();
        if (!esDelimitador(")")) {
            for (;;) {
                if (actual.type != TokenType::Identificador)
                    error("se esperaba el nombre de un parámetro del hilo");
                ParamFuncion p;
                p.nombre = actual.lexeme;
                avanzar();
                // Argumento del hilo: `hilo t(x) ... fin` captura el valor de
                // `x` del ámbito creador (captura por valor, como en C#).
                esperarOperador(":");
                p.valorInicial = parseExpresion();
                fn->parametros.push_back(p);
                if (esDelimitador(",")) { avanzar(); continue; }
                break;
            }
        }
        esperarDelimitador(")");
    }
    fn->cuerpo = parseBloque({"fin"});
    esperarReservada("fin");
    nodo->cuerpo = std::move(fn);
    return nodo;
}

// esperar expresion  (Thread.Join)
SentPtr Parser::parseEsperar() {
    int l = actual.line;
    avanzar();  // consume "esperar"
    auto nodo = std::make_unique<Esperar>();
    nodo->linea = l;
    nodo->hilo = parseExpresion();
    consumirFinDeSentencia();
    return nodo;
}

// bloquear(expresion) ... fin  (lock)
SentPtr Parser::parseBloquear() {
    int l = actual.line;
    avanzar();  // consume "bloquear"
    esperarDelimitador("(");
    auto nodo = std::make_unique<Bloquear>();
    nodo->linea = l;
    nodo->cerrojo = parseExpresion();
    esperarDelimitador(")");
    nodo->cuerpo = parseBloque({"fin"});
    esperarReservada("fin");
    return nodo;
}

// lanzar expresion
SentPtr Parser::parseLanzar() {
    int l = actual.line;
    avanzar();  // consume "lanzar"
    auto nodo = std::make_unique<Lanzar>();
    nodo->linea = l;
    nodo->excepcion = parseExpresion();
    consumirFinDeSentencia();
    return nodo;
}

// intentar { ... } atrapar (ident : TipoClase?) { ... } [atrapar ...]* [finalmente { ... }] fin
SentPtr Parser::parseIntentarAtrapar() {
    int l = actual.line;
    avanzar();  // consume "intentar"
    auto nodo = std::make_unique<IntentarAtrapar>();
    nodo->linea = l;

    // Bloque "intentar": termina en 'atrapar', 'finalmente' o 'fin'.
    nodo->intento = parseBloque({"atrapar", "finalmente", "fin"});

    // Capturas "atrapar (ident : TipoClase?) { ... }" (una o más).
    while (esReservada("atrapar")) {
        avanzar();  // consume "atrapar"
        esperarDelimitador("(");
        if (actual.type != TokenType::Identificador)
            error("se esperaba el nombre de la variable de excepción después de 'atrapar ('");
        RamaAtrapar rama;
        rama.variable = actual.lexeme;
        avanzar();
        // Anotación opcional de tipo: "atrapar (e: Error)"
        if (esOperador(":")) {
            avanzar();
            if (actual.type != TokenType::Identificador)
                error("se esperaba un nombre de tipo después de ':' en 'atrapar'");
            rama.tipoClase = actual.lexeme;
            avanzar();
        }
        esperarDelimitador(")");
        rama.cuerpo = parseBloque({"atrapar", "finalmente", "fin"});
        nodo->capturas.push_back(std::move(rama));
    }

    // Bloque "finalmente" opcional.
    if (esReservada("finalmente")) {
        avanzar();
        nodo->finalmente = parseBloque({"fin"});
    }

    esperarReservada("fin");
    return nodo;
}

// macro nombre(p0, p1, ...) ... fin
// Los parámetros son nombres sin tipo: reciben expresiones sin evaluar (AST).
SentPtr Parser::parseMacro() {
    int l = actual.line;
    avanzar();  // consume "macro"
    // El nombre de una macro puede ser un identificador o una palabra
    // reservada (p.ej. "macro lanzar(x)" define una macro llamada "lanzar",
    // aunque "lanzar" sea palabra reservada del lenguaje).
    if (actual.type != TokenType::Identificador && actual.type != TokenType::PalabraReservada)
        error("se esperaba el nombre de la macro");
    auto nodo = std::make_unique<MacroDef>();
    nodo->linea = l;
    nodo->nombre = actual.lexeme;
    avanzar();
    esperarDelimitador("(");
    if (!esDelimitador(")")) {
        for (;;) {
            if (actual.type != TokenType::Identificador)
                error("se esperaba el nombre de un parámetro de macro");
            nodo->parametros.push_back(actual.lexeme);
            avanzar();
            if (esDelimitador(",")) { avanzar(); continue; }
            break;
        }
    }
    esperarDelimitador(")");
    nodo->cuerpo = parseBloque({"fin"});
    esperarReservada("fin");
    return nodo;
}

// quote ... fin: produce una expresion (cuasi-cita) en tiempo de expansion.
ExprPtr Parser::parseQuote() {
    int l = actual.line;
    avanzar();  // consume "quote"
    auto nodo = std::make_unique<CitaExpr>();
    nodo->linea = l;
    nodo->cuerpo = parseBloque({"fin"});
    esperarReservada("fin");
    return nodo;
}

std::vector<ExprPtr> Parser::parseListaExpresiones() {
    std::vector<ExprPtr> v;
    v.push_back(parseExpresion());
    while (esDelimitador(",")) {
        avanzar();
        v.push_back(parseExpresion());
    }
    return v;
}

// ---------------------------------------------------------------------------
// Expresiones (descenso recursivo con precedencia tipo C/Lua)
// ---------------------------------------------------------------------------
namespace {
ExprPtr mkBinaria(const std::string& op, ExprPtr a, ExprPtr b) {
    auto n = std::make_unique<Binaria>();
    n->op = op;
    n->izq = std::move(a);
    n->der = std::move(b);
    return n;
}
}  // namespace

ExprPtr Parser::parseExpresion() {
    return parseTernario();
}

ExprPtr Parser::parseTernario() {
    ExprPtr cond = parseO();
    if (esOperador("?")) {
        avanzar();
        ExprPtr siCierto = parseExpresion();
        esperarOperador(":");
        ExprPtr siFalso = parseExpresion();
        auto t = std::make_unique<Ternaria>();
        t->condicion = std::move(cond);
        t->siCierto = std::move(siCierto);
        t->siFalso = std::move(siFalso);
        return t;
    }
    return cond;
}

ExprPtr Parser::parseO() {
    ExprPtr e = parseY();
    while (esOperador("||")) { avanzar(); e = mkBinaria("||", std::move(e), parseY()); }
    return e;
}

ExprPtr Parser::parseY() {
    ExprPtr e = parseRelacional();
    while (esOperador("&&")) { avanzar(); e = mkBinaria("&&", std::move(e), parseRelacional()); }
    return e;
}

// Relacionales e igualdad comparten un solo nivel de precedencia (asociativo
// por la izquierda), tal como C/Python/Lua: <, >, <=, >=, ~=, == y !=.
ExprPtr Parser::parseRelacional() {
    ExprPtr e = parseConcatenacion();
    while (esOperador("<") || esOperador(">") || esOperador("<=") || esOperador(">=") ||
           esOperador("==") || esOperador("!=") || esOperador("~=")) {
        std::string op = actual.lexeme;
        avanzar();
        e = mkBinaria(op, std::move(e), parseConcatenacion());
    }
    // Operador "es": expr es NombreClase
    if (esReservada("es")) {
        avanzar();
        if (actual.type != TokenType::Identificador)
            error("se esperaba un nombre de clase después de 'es'");
        std::string clase = parseNombreTipoCalificado();
        parseArgsTipoGenericos();  // PLAN_GENERICOS.md: "expr es Contenedor<T>" — se acepta y se descarta (ver extiende/implementa)
        auto n = std::make_unique<EsExpr>();
        n->objeto = std::move(e);
        n->clase = clase;
        e = std::move(n);
    }
    return e;
}

// Asociativa por la derecha: a..b..c == a..(b..c).
ExprPtr Parser::parseConcatenacion() {
    ExprPtr e = parseAditivo();
    if (esOperador("..")) {
        avanzar();
        e = mkBinaria("..", std::move(e), parseConcatenacion());
    }
    return e;
}

ExprPtr Parser::parseAditivo() {
    ExprPtr e = parseMultiplicativo();
    while (esOperador("+") || esOperador("-")) {
        std::string op = actual.lexeme;
        avanzar();
        e = mkBinaria(op, std::move(e), parseMultiplicativo());
    }
    return e;
}

ExprPtr Parser::parseMultiplicativo() {
    ExprPtr e = parseUnario();
    while (esOperador("*") || esOperador("/") || esOperador("%")) {
        std::string op = actual.lexeme;
        avanzar();
        e = mkBinaria(op, std::move(e), parseUnario());
    }
    return e;
}

ExprPtr Parser::parseUnario() {
    // Interpolación de macros: $expr (típicamente dentro de quote).
    if (esOperador("$")) {
        int l = actual.line;
        avanzar();
        auto i = std::make_unique<InterpolacionExpr>();
        i->linea = l;
        i->expresion = parseUnario();
        return i;
    }
    // Símbolo al estilo de Julia: :nombre (equivalente a Symbol). También se
    // aceptan operadores como símbolo (:+, :*, :==, ...) porque Expr(:binaria,
    // :+, ...) los usa para construir código. No interfiere con anotaciones de
    // tipo ni con el ':' de los diccionarios: esos se consumen en sus propios
    // productores, antes de llegar a parseUnario().
    auto simboloValido = [&]() {
        const Token& s = lexer.verSiguiente();
        // Las palabras reservadas también son símbolos válidos (:macro,
        // :nulo, :fin, ...), necesarios para Expr(:macro, ...).
        if (s.type == TokenType::Identificador || s.type == TokenType::PalabraReservada)
            return true;
        if (s.type != TokenType::Operador) return false;
        static const std::set<std::string> operadoresSimbolo = {
            "+", "-", "*", "/", "%", "^", "!", "==", "!=", "<", ">", "<=", ">=",
            "&&", "||", ".."};
        return operadoresSimbolo.count(s.lexeme) != 0;
    };
    if (esOperador(":") && simboloValido()) {
        int l = actual.line;
        avanzar();
        auto s = std::make_unique<SimboloExpr>();
        s->nombre = actual.lexeme;
        s->linea = l;
        avanzar();
        return s;
    }
    if (esOperador("-")) {
        avanzar();
        auto u = std::make_unique<Unaria>();
        u->op = "-";
        u->operando = parseUnario();
        return u;
    }
    return parsePotencia();
}

ExprPtr Parser::parsePotencia() {
    ExprPtr base = parsePostfijo();
    if (esOperador("^")) {
        avanzar();
        // Asociatividad derecha: el exponente puede llevar unario (p.ej. 2^-3).
        return mkBinaria("^", std::move(base), parseUnario());
    }
    return base;
}

ExprPtr Parser::parsePostfijo() {
    ExprPtr e = parsePrimario();
    for (;;) {
        if (esDelimitador("(")) {
            e = parseLlamada(std::move(e));
        } else if (esOperador("::")) {
            // Turbofish (PLAN_GENERICOS.md): "identidad::<numero>(5)". Es la
            // única forma de dar argumentos de tipo explícitos en posición de
            // expresión — "identidad<numero>(5)" sería ambiguo con una
            // comparación encadenada, ver "Resolución de la ambigüedad '<'/'>'".
            avanzar();  // consume '::'
            esperarOperador("<");
            std::vector<std::string> tipoArgs;
            for (;;) {
                if (actual.type != TokenType::Identificador)
                    error("se esperaba un nombre de tipo dentro de '::<...>'");
                tipoArgs.push_back(parseNombreTipoCalificado());
                if (esDelimitador(",")) { avanzar(); continue; }
                break;
            }
            cerrarAngulo();
            if (!esDelimitador("("))
                error("se esperaba '(' después de '::<...>' (turbofish)");
            e = parseLlamada(std::move(e), std::move(tipoArgs));
        } else if (esDelimitador("[")) {
            avanzar();
            saltarNuevasLineas();
            ExprPtr idx = parseExpresion();
            saltarNuevasLineas();
            esperarDelimitador("]");
            auto a = std::make_unique<AccesoIndice>();
            a->objeto = std::move(e);
            a->indice = std::move(idx);
            e = std::move(a);
        } else if (esOperador(".")) {
            avanzar();
            // Tras '.', el nombre de miembro se acepta aunque coincida con una
            // palabra reservada de POO (p. ej. "mate.base"): el contexto ya
            // desambigua que es un nombre de campo/método, no la palabra clave.
            if (actual.type != TokenType::Identificador && actual.type != TokenType::PalabraReservada)
                error("se esperaba un nombre de miembro después de '.'");
            auto m = std::make_unique<AccesoMiembro>();
            m->objeto = std::move(e);
            m->miembro = actual.lexeme;
            m->linea = actual.line;  // usado por el control de acceso de PLAN_POO.md (Reto 6)
            avanzar();
            e = std::move(m);
        } else if (esOperador("++") || esOperador("--")) {
            auto p = std::make_unique<PostOperador>();
            p->op = actual.lexeme;
            avanzar();
            p->operando = std::move(e);
            e = std::move(p);
        } else {
            break;
        }
    }
    return e;
}

ExprPtr Parser::parsePrimario() {
    Token tk = actual;

    if (tk.type == TokenType::Entero || tk.type == TokenType::Flotante) {
        avanzar();
        auto n = std::make_unique<LitNumero>();
        n->valor = std::stod(tk.lexeme);
        n->esEntero = (tk.type == TokenType::Entero);
        n->lexema = tk.lexeme;
        n->linea = tk.line;
        return n;
    }

    if (tk.type == TokenType::Cadena) {
        avanzar();
        auto n = std::make_unique<LitCadena>();
        n->valor = tk.lexeme;
        n->linea = tk.line;
        return n;
    }

    if (tk.type == TokenType::PalabraReservada) {
        if (tk.lexeme == "cierto" || tk.lexeme == "verdadero") {
            avanzar();
            auto n = std::make_unique<LitLogico>();
            n->valor = true;
            n->linea = tk.line;
            return n;
        }
        if (tk.lexeme == "falso") {
            avanzar();
            auto n = std::make_unique<LitLogico>();
            n->valor = false;
            n->linea = tk.line;
            return n;
        }
        if (tk.lexeme == "nulo") {
            avanzar();
            auto n = std::make_unique<LitNulo>();
            n->linea = tk.line;
            return n;
        }
        if (tk.lexeme == "nuevo") {
            return parseNuevo();
        }
        if (tk.lexeme == "este") {
            avanzar();
            auto n = std::make_unique<AccesoEste>();
            n->linea = tk.line;
            return n;
        }
        if (tk.lexeme == "incluir") {
            // mod = incluir("modulo"): ResolutorModulos::adaptarIncluirComoModulo
            // lo convierte en un import de namespace.
            avanzar();
            esperarDelimitador("(");
            if (actual.type != TokenType::Cadena)
                error("se esperaba el nombre del módulo entre comillas dentro de 'incluir(...)'");
            auto ruta = std::make_unique<LitCadena>();
            ruta->valor = actual.lexeme;
            ruta->linea = actual.line;
            avanzar();
            esperarDelimitador(")");
            auto id = std::make_unique<Identificador>();
            id->nombre = "incluir";
            id->linea = tk.line;
            auto llamada = std::make_unique<Llamada>();
            llamada->linea = tk.line;
            llamada->destino = std::move(id);
            llamada->argumentos.push_back(std::move(ruta));
            return llamada;
        }
        if (tk.lexeme == "fun" || tk.lexeme == "funcion")
            return parseFuncionAnonima();
        if (tk.lexeme == "quote")
            return parseQuote();
        // `enum` es un pseudo-espacio de nombres usado solo como objetivo de
        // `enum.valores(Tipo)`; por si mismo no es un valor expresable.
        if (tk.lexeme == "enum") {
            avanzar();
            auto n = std::make_unique<Identificador>();
            n->nombre = "enum";
            n->linea = tk.line;
            return n;
        }
        error("expresión inesperada: palabra reservada '" + tk.lexeme + "'");
    }

    // @macro arg0, arg1, ... — los argumentos se parsean como expresiones
    // pero NO se evalúan: se entregan como AST al cuerpo de la macro.
    if (esOperador("@")) {
        avanzar();
        if (actual.type != TokenType::Identificador && actual.type != TokenType::PalabraReservada)
            error("se esperaba el nombre de la macro después de '@'");
        auto m = std::make_unique<MacroInvocacion>();
        m->linea = tk.line;
        m->nombre = actual.lexeme;
        avanzar();
        if (esDelimitador("(")) {
            // Forma opcional con paréntesis: @macro(a, b)
            avanzar();
            if (!esDelimitador(")")) {
                m->argumentos = parseListaExpresiones();
            }
            esperarDelimitador(")");
        } else if (!esFinDeLinea() && !esEOF() && !esTerminadorBloque() &&
                   !esDelimitador(")") && !esDelimitador("]") && !esDelimitador("}") &&
                   !esOperador("=") && !esDelimitador(",")) {
            // Forma Julia: @macro expr (un argumento) o @macro a, b (varios).
            // parseExpresion absorbe los operadores, así que "@mostrar 2 + 2"
            // es una sola expresión, no tres argumentos.
            m->argumentos.push_back(parseExpresion());
            while (esDelimitador(",")) {
                avanzar();
                m->argumentos.push_back(parseExpresion());
            }
        }
        return m;
    }

    if (tk.type == TokenType::Identificador) {
        avanzar();
        auto n = std::make_unique<Identificador>();
        n->nombre = tk.lexeme;
        n->linea = tk.line;
        return n;
    }

    if (esOperador("...")) {
        avanzar();
        auto n = std::make_unique<VarArgs>();
        n->linea = tk.line;
        return n;
    }

    if (esDelimitador("(")) {
        avanzar();
        saltarNuevasLineas();
        ExprPtr e = parseExpresion();
        saltarNuevasLineas();
        esperarDelimitador(")");
        return e;
    }

    if (esDelimitador("[")) return parseLista();
    if (esDelimitador("{")) return parseDiccionario();

    error("se esperaba una expresión (se encontró '" + actual.lexeme + "')");
}

ExprPtr Parser::parseLlamada(ExprPtr destino, std::vector<std::string> tipoArgsExplicitos) {
    avanzar();  // (
    auto c = std::make_unique<Llamada>();
    c->destino = std::move(destino);
    c->tipoArgsExplicitos = std::move(tipoArgsExplicitos);
    saltarNuevasLineas();
    if (!esDelimitador(")")) {
        for (;;) {
            c->argumentos.push_back(parseExpresion());
            saltarNuevasLineas();
            if (esDelimitador(",")) { avanzar(); saltarNuevasLineas(); continue; }
            break;
        }
    }
    esperarDelimitador(")");
    return c;
}

ExprPtr Parser::parseLista() {
    avanzar();  // [
    auto l = std::make_unique<ListaLiteral>();
    saltarNuevasLineas();
    if (!esDelimitador("]")) {
        for (;;) {
            l->elementos.push_back(parseExpresion());
            saltarNuevasLineas();
            if (esDelimitador(",")) { avanzar(); saltarNuevasLineas(); continue; }
            break;
        }
    }
    esperarDelimitador("]");
    return l;
}

ExprPtr Parser::parseDiccionario() {
    avanzar();  // {
    auto d = std::make_unique<DiccionarioLiteral>();
    saltarNuevasLineas();
    if (!esDelimitador("}")) {
        for (;;) {
            ParDic par;
            par.clave = parseExpresion();
            esperarOperador(":");
            saltarNuevasLineas();
            par.valor = parseExpresion();
            d->pares.push_back(std::move(par));
            saltarNuevasLineas();
            if (esDelimitador(",")) { avanzar(); saltarNuevasLineas(); continue; }
            break;
        }
    }
    esperarDelimitador("}");
    return d;
}

// ---------------------------------------------------------------------------
// Nuevos parseos para POO
// ---------------------------------------------------------------------------

ExprPtr Parser::parseNuevo() {
    int l = actual.line;
    avanzar(); // consume 'nuevo'
    if (actual.type != TokenType::Identificador)
        error("se esperaba el nombre de la clase después de 'nuevo'");

    auto nodo = std::make_unique<NuevoExpr>();
    nodo->linea = l;

    // Detectar "nuevo tipo[tamano]" (arreglo fijo) vs "nuevo Clase(...)".
    TipoAnotado base = mapearNombreTipo(actual.lexeme);
    std::string nombreTipo;
    if (base == TipoAnotado::Objeto)
        nombreTipo = parseNombreTipoCalificado();
    else {
        nombreTipo = actual.lexeme;
        avanzar();
    }
    std::vector<std::string> tipoArgs = parseArgsTipoGenericos();

    if (esDelimitador("[")) {
        nodo->esArreglo = true;
        nodo->clase = nombreTipo;
        nodo->tipoArgs = tipoArgs;
        nodo->tipoElemento = base;
        nodo->tipoElementoClase = (base == TipoAnotado::Objeto) ? nombreTipo : "";
        while (esDelimitador("[")) {
            avanzar(); // consume '['
            nodo->tamanosArreglo.push_back(parseExpresion());
            esperarDelimitador("]");
        }
        return nodo;
    }

    nodo->clase = nombreTipo;
    nodo->tipoArgs = tipoArgs;
    esperarDelimitador("(");
    saltarNuevasLineas();
    if (!esDelimitador(")")) {
        for (;;) {
            nodo->argumentos.push_back(parseExpresion());
            saltarNuevasLineas();
            if (esDelimitador(",")) { avanzar(); saltarNuevasLineas(); continue; }
            break;
        }
    }
    esperarDelimitador(")");
    return nodo;
}

SentPtr Parser::parseLlamadaBase() {
    int l = actual.line;
    avanzar(); // consume 'base'
    auto nodo = std::make_unique<LlamadaBase>();
    nodo->linea = l;
    esperarDelimitador("(");
    saltarNuevasLineas();
    if (!esDelimitador(")")) {
        for (;;) {
            nodo->argumentos.push_back(parseExpresion());
            saltarNuevasLineas();
            if (esDelimitador(",")) { avanzar(); saltarNuevasLineas(); continue; }
            break;
        }
    }
    esperarDelimitador(")");
    consumirFinDeSentencia();
    return nodo;
}

CampoDef Parser::parseCampoDef() {
    if (actual.type != TokenType::Identificador)
        error("se esperaba el nombre del campo");
    CampoDef c;
    c.nombre = actual.lexeme;
    c.linea = actual.line;
    avanzar();
    esperarOperador(":");
    if (actual.type != TokenType::Identificador)
        error("se esperaba un tipo después de ':' en la declaración de campo");
    parseTipoAnotado(c.tipoAnotado, c.tipoClase, c.tipoArgs, c.tipoElemento, c.tipoElementoClase, c.tamanosArreglo);
    if (esOperador("=")) {
        avanzar();
        c.valorDefecto = parseExpresion();
    }
    consumirFinDeSentencia();
    return c;
}

MetodoDef Parser::parseMetodoDef(const std::string& nombreClase, bool fuerzaAbstracto) {
    int l = actual.line;
    // Consume 'funcion' o 'fun'
    if (!(esReservada("funcion") || esReservada("fun")))
        error("se esperaba 'funcion' en la definición de método");
    avanzar();
    if (actual.type != TokenType::Identificador)
        error("se esperaba el nombre del método");
    MetodoDef m;
    m.linea = l;
    m.nombre = actual.lexeme;
    m.esConstructor = (m.nombre == nombreClase);
    m.esAbstracto = fuerzaAbstracto;
    avanzar();
    m.genericos = parseParametrosGenericos();

    esperarDelimitador("(");
    if (!esDelimitador(")")) {
        for (;;) {
            if (esOperador("...")) {
                // variádico no soportado en métodos por ahora; tratar como parámetro especial
                avanzar();
                break;
            }
            if (actual.type != TokenType::Identificador)
                error("se esperaba el nombre de un parámetro");
            ParamFuncion param;
            param.nombre = actual.lexeme;
            avanzar();
            if (esOperador("?")) {
                param.opcional = true;
                avanzar();
            }
            if (esOperador(":")) {
                avanzar();
                parseTipoAnotado(param.tipo, param.tipoClase, param.tipoArgs,
                                 param.tipoElemento, param.tipoElementoClase, param.tamanosArreglo,
                                 &param.esReferencia, &param.esReferenciaConst);
            }
            if (esOperador("=")) {
                avanzar();
                param.valorDefecto = parseExpresion();
            }
            m.parametros.push_back(std::move(param));
            if (esDelimitador(",")) { avanzar(); continue; }
            break;
        }
    }
    esperarDelimitador(")");

    // Tipo de retorno opcional
    if (esOperador(":")) {
        avanzar();
        if (actual.type != TokenType::Identificador)
            error("se esperaba un tipo de retorno válido");
        parseTipoAnotado(m.tipoRetorno, m.tipoRetornoClase, m.tipoRetornoArgs,
                         m.tipoRetornoElemento, m.tipoRetornoElementoClase, m.tamanosRetornoArreglo);
    }
    parseClausulaDonde(m.genericos);

    // Marcador 'sobreescribir' opcional
    if (esReservada("sobreescribir")) {
        m.esSobreescritura = true;
        avanzar();
    }

    if (m.esAbstracto) {
        // si está marcado como abstracto, no habrá cuerpo
        m.cuerpo = ListaSent();
        consumirFinDeSentencia();
    } else {
        m.cuerpo = parseBloque({"fin"});
        esperarReservada("fin");
    }
    return m;
}

SentPtr Parser::parseClase(bool esAbstracta) {
    int l = actual.line;
    avanzar(); // consume 'clase'
    if (actual.type != TokenType::Identificador)
        error("se esperaba el nombre de la clase");
    std::string nombre = actual.lexeme;
    avanzar();
    std::vector<ParametroGenerico> genericos = parseParametrosGenericos();

    std::string padre = "";
    std::vector<std::string> interfaces;

    if (esReservada("extiende")) {
        avanzar();
        if (actual.type != TokenType::Identificador)
            error("se esperaba el nombre de la clase padre después de 'extiende'");
        padre = parseNombreTipoCalificado();
        // PLAN_GENERICOS.md: "extiende Base<numero>" — se acepta la sintaxis;
        // la sustitución de tipo en la clase base queda para una fase futura
        // (v1 solo verifica bounds en sitios de uso directo, ver el plan).
        parseArgsTipoGenericos();
    }

    if (esReservada("implementa")) {
        avanzar();
        for (;;) {
            if (actual.type != TokenType::Identificador)
                error("se esperaba un nombre de interfaz después de 'implementa'");
            interfaces.push_back(parseNombreTipoCalificado());
            // PLAN_GENERICOS.md: "implementa Contenedor<T>" — idem extiende.
            parseArgsTipoGenericos();
            if (esDelimitador(",")) { avanzar(); continue; }
            break;
        }
    }

    saltarNuevasLineas();
    std::vector<CampoDef> campos;
    std::vector<MetodoDef> metodos;

    while (!esReservada("fin")) {
        ModificadorAcceso acceso = ModificadorAcceso::Publico;
        bool esEstatico = false;
        bool esAbstractoMiembro = false;

        if (esReservada("publico") || esReservada("pub")) { acceso = ModificadorAcceso::Publico; avanzar(); }
        else if (esReservada("privado") || esReservada("priv")) { acceso = ModificadorAcceso::Privado; avanzar(); }
        else if (esReservada("protegido") || esReservada("prot")) { acceso = ModificadorAcceso::Protegido; avanzar(); }

        if (esReservada("estatico")) { esEstatico = true; avanzar(); }
        if (esReservada("abstracto")) { esAbstractoMiembro = true; avanzar(); }

        if (esReservada("funcion") || esReservada("fun")) {
            MetodoDef m = parseMetodoDef(nombre, esAbstractoMiembro);
            m.acceso = acceso;
            m.esEstatico = esEstatico;
            metodos.push_back(std::move(m));
        } else if (actual.type == TokenType::Identificador) {
            CampoDef c = parseCampoDef();
            c.acceso = acceso;
            c.esEstatico = esEstatico;
            campos.push_back(std::move(c));
        } else {
            error("se esperaba un campo o método dentro de la clase");
        }

        saltarNuevasLineas();
    }

    esperarReservada("fin");
    auto nodo = std::make_unique<ClaseDef>();
    nodo->linea = l;
    nodo->nombre = nombre;
    nodo->genericos = std::move(genericos);
    nodo->padre = padre;
    nodo->interfaces = interfaces;
    nodo->esAbstracta = esAbstracta;
    nodo->campos = std::move(campos);
    nodo->metodos = std::move(metodos);
    return nodo;
}

SentPtr Parser::parseEstructura() {
    int l = actual.line;
    avanzar(); // consume 'estructura'
    if (actual.type != TokenType::Identificador)
        error("se esperaba el nombre de la estructura");
    std::string nombre = actual.lexeme;
    avanzar();
    std::vector<ParametroGenerico> genericos = parseParametrosGenericos();
    saltarNuevasLineas();
    std::vector<CampoDef> campos;
    std::vector<MetodoDef> metodos;
    while (!esReservada("fin")) {
        // No admite 'protegido' ni 'abstracto' por diseño
        ModificadorAcceso acceso = ModificadorAcceso::Publico;
        bool esEstatico = false;
        if (esReservada("publico") || esReservada("pub")) { acceso = ModificadorAcceso::Publico; avanzar(); }
        else if (esReservada("privado") || esReservada("priv")) { acceso = ModificadorAcceso::Privado; avanzar(); }
        if (esReservada("estatico")) { esEstatico = true; avanzar(); }

        if (esReservada("funcion") || esReservada("fun")) {
            MetodoDef m = parseMetodoDef(nombre);
            m.acceso = acceso;
            m.esEstatico = esEstatico;
            metodos.push_back(std::move(m));
        } else if (actual.type == TokenType::Identificador) {
            CampoDef c = parseCampoDef();
            c.acceso = acceso;
            c.esEstatico = esEstatico;
            campos.push_back(std::move(c));
        } else {
            error("se esperaba un campo o método dentro de la estructura");
        }
        saltarNuevasLineas();
    }
    esperarReservada("fin");
    auto nodo = std::make_unique<EstructuraDef>();
    nodo->linea = l;
    nodo->nombre = nombre;
    nodo->genericos = std::move(genericos);
    nodo->campos = std::move(campos);
    nodo->metodos = std::move(metodos);
    return nodo;
}

SentPtr Parser::parseInterfaz() {
    int l = actual.line;
    avanzar(); // consume 'interfaz'
    if (actual.type != TokenType::Identificador)
        error("se esperaba el nombre de la interfaz");
    std::string nombre = actual.lexeme;
    avanzar();
    std::vector<ParametroGenerico> genericos = parseParametrosGenericos();
    saltarNuevasLineas();
    std::vector<MetodoDef> metodos;
    while (!esReservada("fin")) {
        if (esReservada("funcion") || esReservada("fun")) {
            MetodoDef m = parseMetodoDef(nombre, /*fuerzaAbstracto=*/true);
            m.acceso = ModificadorAcceso::Publico;
            metodos.push_back(std::move(m));
        } else {
            error("las interfaces solo pueden contener firmas de métodos");
        }
        saltarNuevasLineas();
    }
    esperarReservada("fin");
    auto nodo = std::make_unique<InterfazDef>();
    nodo->linea = l;
    nodo->nombre = nombre;
    nodo->genericos = std::move(genericos);
    nodo->metodos = std::move(metodos);
    return nodo;
}

SentPtr Parser::parseEnum() {
    int l = actual.line;
    avanzar();  // consume 'enum'
    if (actual.type != TokenType::Identificador)
        error("se esperaba el nombre del enumerador después de 'enum'");

    auto nodo = std::make_unique<EnumDef>();
    nodo->linea = l;
    nodo->nombre = actual.lexeme;
    avanzar();

    // El ':' despues del nombre es opcional (la sintaxis lo muestra, pero no
    // aporta informacion; se consume si esta presente).
    if (esOperador(":"))
        avanzar();

    saltarNuevasLineas();

    long long siguienteValor = 0;
    while (!esReservada("fin") && !esEOF()) {
        if (actual.type != TokenType::Identificador)
            error("se esperaba el nombre de un miembro del enumerador");

        EnumMiembro miembro;
        miembro.nombre = actual.lexeme;
        avanzar();

        bool negativo = false;
        if (esOperador("=")) {
            avanzar();
            if (esOperador("-")) {
                negativo = true;
                avanzar();
            }
            if (actual.type != TokenType::Entero)
                error("se esperaba un valor entero para el miembro '" + miembro.nombre + "'");
            miembro.valor = std::stoll(actual.lexeme);
            if (negativo) miembro.valor = -miembro.valor;
            miembro.tieneValor = true;
            siguienteValor = miembro.valor + 1;
            avanzar();
        } else {
            miembro.valor = siguienteValor;
            miembro.tieneValor = false;
            siguienteValor++;
        }

        nodo->miembros.push_back(std::move(miembro));

        saltarNuevasLineas();
        if (esDelimitador(",")) {
            avanzar();
            saltarNuevasLineas();
            continue;
        }
        break;
    }

    esperarReservada("fin");
    return nodo;
}
