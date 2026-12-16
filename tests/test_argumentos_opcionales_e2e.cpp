// test_argumentos_opcionales_e2e.cpp — argumentos opcionales y valores por
// defecto en funciones, anónimas, constructores y métodos (C y LLVM).

#include "test_harness.h"

static const harness::CasoTest CASOS[] = {
    { "ao_funcion_nombrada",
      "funcion f(a, b = 2, c?)\n"
      "    escribir(a)\n"
      "    escribir(b)\n"
      "    escribir(c)\n"
      "fin\n"
      "f(1)\n"
      "f(1, 7, 8)\n",
      "1 2 nulo 1 7 8" },

    { "ao_defecto_en_sitio_de_llamada",
      "x = 5\n"
      "funcion f(a = x)\n"
      "    retornar a\n"
      "fin\n"
      "x = 9\n"
      "escribir(f())\n",
      "9" },

    { "ao_funcion_como_valor",
      "funcion f(a, b = 3)\n"
      "    retornar a + b\n"
      "fin\n"
      "g = f\n"
      "escribir(g(1))\n"
      "escribir(g(1, 4))\n",
      "4 5" },

    { "ao_funcion_anonima",
      "f = fun(a, b = 10) retornar a + b fin\n"
      "escribir(f(1))\n"
      "escribir(f(1, 2))\n",
      "11 3" },

    { "ao_clase_constructor_y_estatico",
      "clase C\n"
      "    fun C(x = 4)\n"
      "        este.x = x\n"
      "    fin\n"
      "    fun suma(a, b = 3)\n"
      "        retornar a + b\n"
      "    fin\n"
      "    estatico funcion crear(x = 9)\n"
      "        retornar nuevo C(x)\n"
      "    fin\n"
      "fin\n"
      "c = nuevo C()\n"
      "escribir(c.x)\n"
      "escribir(c.suma(1))\n"
      "escribir(C.crear().x)\n",
      "4 4 9" },

    { "ao_despacho_dinamico_por_clase",
      "clase A\n"
      "    fun m(x = 1)\n"
      "        retornar x\n"
      "    fin\n"
      "fin\n"
      "clase B\n"
      "    fun m(x = 2)\n"
      "        retornar x\n"
      "    fin\n"
      "fin\n"
      "a = nuevo A()\n"
      "b = nuevo B()\n"
      "escribir(a.m())\n"
      "escribir(b.m())\n",
      "1 2" },

    { "ao_opcional_en_metodo_y_anonima",
      "f = fun(x?) retornar x fin\n"
      "clase C\n"
      "    fun m(x?) \n"
      "        retornar x\n"
      "    fin\n"
      "fin\n"
      "c = nuevo C()\n"
      "escribir(f())\n"
      "escribir(c.m())\n",
      "nulo nulo" },
};

int main(int argc, char* argv[]) {
    return harness::ejecutar_main(argc, argv, CASOS, std::size(CASOS));
}
