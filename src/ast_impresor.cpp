// ast_impresor.cpp

#include "ast_impresor.h"

#include <cstdio>
#include <string>

ImpresorAST::ImpresorAST(std::ostream& salida) : salida(salida), nivel(0) {}

void ImpresorAST::imprimir(Nodo& nodo) {
    nodo.aceptar(*this);
}

void ImpresorAST::linea(const std::string& texto) {
    for (int i = 0; i < nivel; ++i)
        salida << "  ";
    salida << texto << "\n";
}

void ImpresorAST::hijo(Nodo& nodo) {
    ++nivel;
    nodo.aceptar(*this);
    --nivel;
}

void ImpresorAST::hijos(ListaSent& lista) {
    ++nivel;
    for (auto& s : lista)
        s->aceptar(*this);
    --nivel;
}

// Formatea un literal numérico sin decimales innecesarios.
static std::string numeroATexto(double valor, bool esEntero) {
    if (esEntero) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(valor));
        return buf;
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%g", valor);
    return buf;
}

// --- Expresiones -----------------------------------------------------------

void ImpresorAST::visitar(LitNumero& n) {
    linea("Numero " + numeroATexto(n.valor, n.esEntero));
}

void ImpresorAST::visitar(LitCadena& n) {
    linea("Cadena '" + n.valor + "'");
}

void ImpresorAST::visitar(LitLogico& n) {
    linea(std::string("Logico ") + (n.valor ? "cierto" : "falso"));
}

void ImpresorAST::visitar(LitNulo&) {
    linea("Nulo");
}

void ImpresorAST::visitar(Identificador& n) {
    linea("Identificador '" + n.nombre + "'");
}

void ImpresorAST::visitar(Binaria& n) {
    linea("Binaria '" + n.op + "'");
    if (n.izq) hijo(*n.izq);
    if (n.der) hijo(*n.der);
}

void ImpresorAST::visitar(Unaria& n) {
    linea("Unaria '" + n.op + "'");
    if (n.operando) hijo(*n.operando);
}

void ImpresorAST::visitar(PostOperador& n) {
    linea("PostOperador '" + n.op + "'");
    if (n.operando) hijo(*n.operando);
}

void ImpresorAST::visitar(Ternaria& n) {
    linea("Ternaria");
    if (n.condicion) hijo(*n.condicion);
    if (n.siCierto) hijo(*n.siCierto);
    if (n.siFalso) hijo(*n.siFalso);
}

void ImpresorAST::visitar(AccesoIndice& n) {
    linea("AccesoIndice");
    if (n.objeto) hijo(*n.objeto);
    if (n.indice) hijo(*n.indice);
}

void ImpresorAST::visitar(AccesoMiembro& n) {
    linea("AccesoMiembro '." + n.miembro + "'");
    if (n.objeto) hijo(*n.objeto);
}

void ImpresorAST::visitar(Llamada& n) {
    linea("Llamada");
    if (n.destino) hijo(*n.destino);
    for (auto& a : n.argumentos)
        if (a) hijo(*a);
}

void ImpresorAST::visitar(ListaLiteral& n) {
    linea("Lista (" + std::to_string(n.elementos.size()) + ")");
    for (auto& e : n.elementos)
        if (e) hijo(*e);
}

void ImpresorAST::visitar(DiccionarioLiteral& n) {
    linea("Diccionario (" + std::to_string(n.pares.size()) + ")");
    ++nivel;
    for (auto& p : n.pares) {
        linea("Par");
        if (p.clave) hijo(*p.clave);
        if (p.valor) hijo(*p.valor);
    }
    --nivel;
}

void ImpresorAST::visitar(VarArgs&) {
    linea("VarArgs ...");
}

// --- Sentencias ------------------------------------------------------------

void ImpresorAST::visitar(Programa& n) {
    linea("Programa");
    hijos(n.sentencias);
}

void ImpresorAST::visitar(Incluir& n) {
    linea("Incluir \"" + n.modulo + "\"");
}

void ImpresorAST::visitar(ImportarDecl& n) {
    std::string firma = "Importar";
    switch (n.tipo) {
        case TipoImportar::Nombrado: {
            firma += " {";
            for (size_t i = 0; i < n.nombres.size(); ++i) {
                if (i) firma += ",";
                firma += " " + n.nombres[i].origen;
                if (n.nombres[i].alias != n.nombres[i].origen)
                    firma += " como " + n.nombres[i].alias;
            }
            firma += " }";
            break;
        }
        case TipoImportar::Espacio:
            firma += " * como " + n.aliasEspacio;
            break;
        case TipoImportar::PorDefecto:
            firma += " " + n.nombreLocal;
            break;
    }
    firma += " desde \"" + n.ruta + "\"";
    linea(firma);
}

void ImpresorAST::visitar(ExportarDesde& n) {
    std::string firma = "ExportarDesde {";
    for (size_t i = 0; i < n.nombres.size(); ++i) {
        if (i) firma += ",";
        firma += " " + n.nombres[i].origen;
        if (n.nombres[i].alias != n.nombres[i].origen)
            firma += " como " + n.nombres[i].alias;
    }
    firma += " } desde \"" + n.ruta + "\"";
    linea(firma);
}

void ImpresorAST::visitar(Asignacion& n) {
    std::string extra = "";
    if (n.esVar) extra = " [var]";
    else if (n.esConst) extra = " [const]";
    if (n.exportado) extra += n.esDefecto ? " [exportado por defecto]" : " [exportado]";
    linea("Asignacion (" + std::to_string(n.destinos.size()) + " = " +
          std::to_string(n.valores.size()) + ")" + extra);
    ++nivel;
    linea("destinos:");
    for (auto& d : n.destinos)
        if (d) hijo(*d);
    linea("valores:");
    for (auto& v : n.valores)
        if (v) hijo(*v);
    --nivel;
}

void ImpresorAST::visitar(ExprSentencia& n) {
    linea("ExprSentencia");
    if (n.expr) hijo(*n.expr);
}

void ImpresorAST::visitar(Si& n) {
    linea("Si");
    if (n.condicion) hijo(*n.condicion);
    linea("entonces:");
    hijos(n.entonces);
    for (auto& rama : n.osis) {
        linea("osi:");
        if (rama.condicion) hijo(*rama.condicion);
        hijos(rama.cuerpo);
    }
    if (n.tieneSino) {
        linea("sino:");
        hijos(n.sino);
    }
}

void ImpresorAST::visitar(Elegir& n) {
    linea("Elegir");
    if (n.opcion) hijo(*n.opcion);
    for (auto& c : n.casos) {
        linea("caso:");
        for (auto& v : c.valores)
            if (v) hijo(*v);
        hijos(c.cuerpo);
    }
    if (n.tieneDefecto) {
        linea("defecto:");
        hijos(n.defecto);
    }
}

void ImpresorAST::visitar(Desde& n) {
    linea("Desde");
    if (n.inicio) hijo(*n.inicio);
    if (n.condicion) hijo(*n.condicion);
    if (n.incremento) hijo(*n.incremento);
    linea("cuerpo:");
    hijos(n.cuerpo);
}

void ImpresorAST::visitar(Para& n) {
    linea("Para '" + n.variable + "'");
    if (n.iterable) hijo(*n.iterable);
    linea("cuerpo:");
    hijos(n.cuerpo);
}

void ImpresorAST::visitar(Mientras& n) {
    linea("Mientras");
    if (n.condicion) hijo(*n.condicion);
    linea("cuerpo:");
    hijos(n.cuerpo);
}

void ImpresorAST::visitar(Repetir& n) {
    linea("Repetir");
    linea("cuerpo:");
    hijos(n.cuerpo);
    linea("hasta:");
    if (n.condicionHasta) hijo(*n.condicionHasta);
}

void ImpresorAST::visitar(Romper&) {
    linea("Romper");
}

void ImpresorAST::visitar(Continuar&) {
    linea("Continuar");
}

void ImpresorAST::visitar(IrA& n) {
    linea("IrA " + n.nombre);
}

void ImpresorAST::visitar(Etiqueta& n) {
    linea("Etiqueta " + n.nombre + ":");
}

static std::string nombreTipoAst(TipoAnotado t) {
    switch (t) {
        case TipoAnotado::Numero:  return "numero";
        case TipoAnotado::Cadena:  return "cadena";
        case TipoAnotado::Logico:  return "logico";
        case TipoAnotado::Lista:   return "lista";
        case TipoAnotado::Dic:     return "dic";
        case TipoAnotado::Nulo:    return "nulo";
        case TipoAnotado::Arreglo: return "arreglo";
        default: return "";
    }
}

// PLAN_FFI.md: nombre de lexema de un TipoFFI (para --ast, no usado por el
// parser -- el parser va de lexema a enum, no al revés).
static std::string nombreTipoFFI(TipoFFI t) {
    switch (t) {
        case TipoFFI::Numero:    return "numero";
        case TipoFFI::Real32:    return "real32";
        case TipoFFI::Logico:    return "logico";
        case TipoFFI::Cadena:    return "cadena";
        case TipoFFI::Nulo:      return "nulo";
        case TipoFFI::Entero8:   return "entero8";
        case TipoFFI::Entero16:  return "entero16";
        case TipoFFI::Entero32:  return "entero32";
        case TipoFFI::Entero64:  return "entero64";
        case TipoFFI::Natural8:  return "natural8";
        case TipoFFI::Natural16: return "natural16";
        case TipoFFI::Natural32: return "natural32";
        case TipoFFI::Natural64: return "natural64";
        case TipoFFI::Puntero:   return "puntero";
    }
    return "";
}

void ImpresorAST::visitar(FuncionDef& n) {
    std::string firma = "Funcion '" + n.nombre + "' (";
    for (size_t i = 0; i < n.parametros.size(); ++i) {
        if (i) firma += ", ";
        firma += n.parametros[i].nombre;
        if (n.parametros[i].opcional) firma += "?";
        if (n.parametros[i].tipo != TipoAnotado::Ninguno) {
            firma += ":";
            if (n.parametros[i].esReferenciaConst) firma += " const";
            firma += nombreTipoAst(n.parametros[i].tipo);
        }
        if (n.parametros[i].esReferencia) firma += "&";
        if (n.parametros[i].valorDefecto) firma += " [defecto]";
    }
    if (n.variadico)
        firma += (n.parametros.empty() ? "..." : ", ...");
    firma += ")";
    if (n.tipoRetorno != TipoAnotado::Ninguno)
        firma += " -> " + nombreTipoAst(n.tipoRetorno);
    if (n.exportado) firma += n.esDefecto ? " [exportado por defecto]" : " [exportado]";
    if (n.inseguro) firma += " [inseguro]";  // PLAN_FFI.md
    linea(firma);
    linea("cuerpo:");
    hijos(n.cuerpo);
}

void ImpresorAST::visitar(FuncionAnonima& n) {
    std::string firma = "FuncionAnonima (";
    for (size_t i = 0; i < n.parametros.size(); ++i) {
        if (i) firma += ", ";
        firma += n.parametros[i].nombre;
        if (n.parametros[i].opcional) firma += "?";
        if (n.parametros[i].tipo != TipoAnotado::Ninguno) {
            firma += ":";
            if (n.parametros[i].esReferenciaConst) firma += " const";
            firma += nombreTipoAst(n.parametros[i].tipo);
        }
        if (n.parametros[i].esReferencia) firma += "&";
        if (n.parametros[i].valorDefecto) firma += " [defecto]";
    }
    if (n.variadico)
        firma += (n.parametros.empty() ? "..." : ", ...");
    firma += ")";
    linea(firma);
    linea("cuerpo:");
    hijos(n.cuerpo);
}

void ImpresorAST::visitar(Retornar& n) {
    linea("Retornar");
    for (auto& v : n.valores)
        if (v) hijo(*v);
}

// --- POO ---------------------------------------------------------------

static std::string accesoATexto(ModificadorAcceso a) {
    switch (a) {
        case ModificadorAcceso::Publico:   return "publico";
        case ModificadorAcceso::Privado:   return "privado";
        case ModificadorAcceso::Protegido: return "protegido";
    }
    return "publico";
}

// Nombre del tipo anotado de un campo/retorno/parámetro POO, incluyendo el
// nombre de clase cuando el tipo es un objeto definido por el usuario.
static std::string tipoPooATexto(TipoAnotado t, const std::string& clase,
                                 TipoAnotado tipoElemento = TipoAnotado::Ninguno,
                                 const std::string& claseElemento = "") {
    if (t == TipoAnotado::Objeto) return clase;
    if (t == TipoAnotado::Arreglo) {
        std::string el = tipoPooATexto(tipoElemento, claseElemento);
        return el + "[]";
    }
    return nombreTipoAst(t);
}

void ImpresorAST::campo(const CampoDef& c) {
    std::string firma = "Campo '" + c.nombre + "' [" + accesoATexto(c.acceso) + "]";
    if (c.esEstatico) firma += " [estatico]";
    std::string tipo = tipoPooATexto(c.tipoAnotado, c.tipoClase, c.tipoElemento, c.tipoElementoClase);
    if (!tipo.empty()) firma += ": " + tipo;
    linea(firma);
    if (c.valorDefecto) hijo(*c.valorDefecto);
}

void ImpresorAST::metodo(MetodoDef& m) {
    std::string firma = "Metodo '" + m.nombre + "' [" + accesoATexto(m.acceso) + "] (";
    for (size_t i = 0; i < m.parametros.size(); ++i) {
        if (i) firma += ", ";
        firma += m.parametros[i].nombre;
        if (m.parametros[i].opcional) firma += "?";
        std::string tipoParam = tipoPooATexto(m.parametros[i].tipo, m.parametros[i].tipoClase,
                                               m.parametros[i].tipoElemento, m.parametros[i].tipoElementoClase);
        if (!tipoParam.empty()) {
            firma += ":";
            if (m.parametros[i].esReferenciaConst) firma += " const";
            firma += tipoParam;
        }
        if (m.parametros[i].esReferencia) firma += "&";
        if (m.parametros[i].valorDefecto) firma += " [defecto]";
    }
    firma += ")";
    std::string tipoRet = tipoPooATexto(m.tipoRetorno, m.tipoRetornoClase, m.tipoRetornoElemento, m.tipoRetornoElementoClase);
    if (!tipoRet.empty()) firma += " -> " + tipoRet;
    if (m.esEstatico) firma += " [estatico]";
    if (m.esAbstracto) firma += " [abstracto]";
    if (m.esSobreescritura) firma += " [sobreescribir]";
    if (m.esConstructor) firma += " [constructor]";
    linea(firma);
    if (!m.cuerpo.empty()) {
        linea("cuerpo:");
        hijos(m.cuerpo);
    }
}

void ImpresorAST::visitar(ClaseDef& n) {
    std::string firma = "Clase '" + n.nombre + "'";
    if (n.esAbstracta) firma += " [abstracta]";
    if (!n.padre.empty()) firma += " extiende " + n.padre;
    if (!n.interfaces.empty()) {
        firma += " implementa ";
        for (size_t i = 0; i < n.interfaces.size(); ++i) {
            if (i) firma += ", ";
            firma += n.interfaces[i];
        }
    }
    if (n.exportado) firma += n.esDefecto ? " [exportado por defecto]" : " [exportado]";
    linea(firma);
    ++nivel;
    for (const CampoDef& c : n.campos) campo(c);
    for (MetodoDef& m : n.metodos) metodo(m);
    --nivel;
}

void ImpresorAST::visitar(EstructuraDef& n) {
    std::string firma = "Estructura '" + n.nombre + "'";
    if (n.exportado) firma += n.esDefecto ? " [exportado por defecto]" : " [exportado]";
    linea(firma);
    ++nivel;
    for (const CampoDef& c : n.campos) campo(c);
    for (MetodoDef& m : n.metodos) metodo(m);
    --nivel;
}

void ImpresorAST::visitar(InterfazDef& n) {
    std::string firma = "Interfaz '" + n.nombre + "'";
    if (n.exportado) firma += n.esDefecto ? " [exportado por defecto]" : " [exportado]";
    linea(firma);
    ++nivel;
    for (MetodoDef& m : n.metodos) metodo(m);
    --nivel;
}

void ImpresorAST::visitar(EnumDef& n) {
    std::string firma = "Enum '" + n.nombre + "'";
    if (n.exportado) firma += n.esDefecto ? " [exportado por defecto]" : " [exportado]";
    linea(firma);
    ++nivel;
    for (const EnumMiembro& m : n.miembros) {
        std::string texto = m.nombre;
        if (m.tieneValor) texto += " = " + std::to_string(m.valor);
        linea(texto);
    }
    --nivel;
}

void ImpresorAST::visitar(NuevoExpr& n) {
    linea("Nuevo '" + n.clase + "' (" + std::to_string(n.argumentos.size()) + " args)");
    for (auto& a : n.argumentos)
        if (a) hijo(*a);
}

void ImpresorAST::visitar(EsExpr& n) {
    linea("Es '" + n.clase + "'");
    if (n.objeto) hijo(*n.objeto);
}

void ImpresorAST::visitar(AccesoEste&) {
    linea("Este");
}

void ImpresorAST::visitar(LlamadaBase& n) {
    linea("LlamadaBase (" + std::to_string(n.argumentos.size()) + " args)");
    for (auto& a : n.argumentos)
        if (a) hijo(*a);
}

// --- FFI con C (PLAN_FFI.md) --------------------------------------------

void ImpresorAST::visitar(ExternoBloque& n) {
    std::string firma = "Externo";
    if (!n.enlazar.empty()) firma += " enlazar \"" + n.enlazar + "\"";
    linea(firma);
    ++nivel;
    for (const FuncionExterna& f : n.funciones) {
        std::string firmaFn = "Funcion '" + f.nombre + "' (";
        for (size_t i = 0; i < f.parametros.size(); ++i) {
            if (i) firmaFn += ", ";
            firmaFn += f.parametros[i].nombre + ":" + nombreTipoFFI(f.parametros[i].tipo);
        }
        firmaFn += ") -> " + nombreTipoFFI(f.tipoRetorno);
        linea(firmaFn);
    }
    --nivel;
}

void ImpresorAST::visitar(InseguroBloque& n) {
    linea("Inseguro");
    linea("cuerpo:");
    hijos(n.cuerpo);
}

void ImpresorAST::visitar(HiloDef& n) {
    linea("Hilo " + n.nombre);
    if (n.cuerpo) hijo(*n.cuerpo);
}

void ImpresorAST::visitar(Esperar& n) {
    linea("Esperar");
    if (n.hilo) hijo(*n.hilo);
}

void ImpresorAST::visitar(Bloquear& n) {
    linea("Bloquear");
    if (n.cerrojo) hijo(*n.cerrojo);
    linea("cuerpo:");
    hijos(n.cuerpo);
}
