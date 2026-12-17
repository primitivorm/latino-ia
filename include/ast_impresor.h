// ast_impresor.h
//
// Visitante que vuelca el AST como texto indentado. Útil para depurar el
// parser (Fase 3) y como base de la bandera --ast del compilador (Fase 7).

#ifndef AST_IMPRESOR_H
#define AST_IMPRESOR_H

#include <ostream>
#include "ast.h"

class ImpresorAST : public Visitante {
public:
    explicit ImpresorAST(std::ostream& salida);

    // Imprime el subárbol cuya raíz es `nodo`.
    void imprimir(Nodo& nodo);

    // Expresiones
    void visitar(LitNumero&) override;
    void visitar(LitCadena&) override;
    void visitar(LitLogico&) override;
    void visitar(LitNulo&) override;
    void visitar(Identificador&) override;
    void visitar(Binaria&) override;
    void visitar(Unaria&) override;
    void visitar(PostOperador&) override;
    void visitar(Ternaria&) override;
    void visitar(AccesoIndice&) override;
    void visitar(AccesoMiembro&) override;
    void visitar(Llamada&) override;
    void visitar(ListaLiteral&) override;
    void visitar(DiccionarioLiteral&) override;
    void visitar(VarArgs&) override;
    void visitar(FuncionAnonima&) override;  // función anónima como expresión

    // Sentencias
    void visitar(Programa&) override;
    void visitar(Incluir&) override;
    void visitar(ImportarDecl&) override;
    void visitar(ExportarDesde&) override;
    void visitar(Asignacion&) override;
    void visitar(ExprSentencia&) override;
    void visitar(Si&) override;
    void visitar(Elegir&) override;
    void visitar(Desde&) override;
    void visitar(Para&) override;
    void visitar(Mientras&) override;
    void visitar(Repetir&) override;
    void visitar(Romper&) override;
    void visitar(Continuar&) override;
    void visitar(IrA&) override;
    void visitar(Etiqueta&) override;
    void visitar(FuncionDef&) override;
    void visitar(Retornar&) override;

    // POO
    void visitar(ClaseDef&) override;
    void visitar(EstructuraDef&) override;
    void visitar(InterfazDef&) override;
    void visitar(NuevoExpr&) override;
    void visitar(EsExpr&) override;
    void visitar(AccesoEste&) override;
    void visitar(LlamadaBase&) override;

    // Enumeradores
    void visitar(EnumDef&) override;

    // FFI con C (PLAN_FFI.md)
    void visitar(ExternoBloque&) override;
    void visitar(InseguroBloque&) override;

    // Hilos (PLAN_HILOS.md)
    void visitar(HiloDef&) override;
    void visitar(Esperar&) override;
    void visitar(Bloquear&) override;

private:
    std::ostream& salida;
    int nivel;

    void linea(const std::string& texto);  // imprime con la sangría actual
    void hijo(Nodo& nodo);                  // visita un hijo con +1 de sangría
    void hijos(ListaSent& lista);
    void campo(const CampoDef&);
    void metodo(MetodoDef&);
};

#endif  // AST_IMPRESOR_H
