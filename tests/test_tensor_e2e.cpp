// test_tensor_e2e.cpp — PLAN_IA.md (IA3): librería nativa `tensor` (y la parte
// de RNG de `ia`) compilada y ejecutada de punta a punta con el binario
// 'latino' real (backend C y variante _llvm registrada por tests/CMakeLists.txt).

#include "test_harness.h"

static const harness::CasoTest CASOS[] = {
    {
        "tensor_crear_y_resumen",
        "incluir \"tensor\"\n"
        "t = tensor.crear([2, 3], \"f32\")\n"
        "escribir(t)\n"
        "escribir(tensor.grado(t))\n"
        "escribir(tensor.tamanio(t))\n"
        "escribir(tensor.tipo(t))\n"
        "escribir(tipo(t))\n"
        "escribir(tensor.es_contiguo(t))\n",
        "<tensor f32 [2, 3]> 2 6 f32 tensor cierto",
    },
    {
        "tensor_desde_lista_y_vistas",
        "incluir \"tensor\"\n"
        "a = tensor.desde_lista([[1, 2, 3], [4, 5, 6]], \"f64\")\n"
        "escribir(tensor.leer(a, [1, 2]))\n"
        "v = tensor.rebanar(a, 1, 1, 3)\n"
        "escribir(tensor.leer(v, [0, 0]))\n"
        "tensor.escribir(v, [1, 1], 42)\n"
        "escribir(tensor.leer(a, [1, 2]))\n"
        "tr = tensor.transponer(a)\n"
        "escribir(tensor.leer(tr, [2, 1]))\n"
        "r = tensor.remodelar(a, [3, 2])\n"
        "escribir(tensor.leer(r, [2, 1]))\n"
        "escribir(tensor.leer(r, [0, 1]))\n"
        "escribir(tensor.es_contiguo(tr))\n",
        "6 2 42 42 42 2 falso",
    },
    {
        "tensor_ops_y_broadcasting",
        "incluir \"tensor\"\n"
        "a = tensor.desde_lista([[1, 2, 3], [4, 5, 6]], \"f64\")\n"
        "b = tensor.desde_lista([10, 20, 30], \"f64\")\n"
        "s = tensor.sumar(a, b)\n"
        "escribir(tensor.leer(s, [0, 0]))\n"
        "escribir(tensor.leer(s, [1, 2]))\n"
        "d = tensor.restar(a, 1)\n"
        "escribir(tensor.leer(d, [0, 0]))\n"
        "m = tensor.multiplicar_escalar(a, 2)\n"
        "escribir(tensor.leer(m, [1, 0]))\n"
        "n = tensor.negativo(a)\n"
        "escribir(tensor.leer(n, [0, 2]))\n"
        "r = tensor.relu(tensor.restar(a, 4))\n"
        "escribir(tensor.leer(r, [0, 1]))\n"
        "escribir(tensor.leer(r, [1, 2]))\n"
        "escribir(tensor.suma_total(a))\n"
        "escribir(tensor.media(a))\n"
        "escribir(tensor.maximo(a))\n"
        "escribir(tensor.minimo(a))\n",
        "11 36 0 8 -3 0 2 21 3.5 6 1",
    },
    {
        "tensor_matmul_f64_y_f32",
        "incluir \"tensor\"\n"
        "a = tensor.desde_lista([[1, 2, 3], [4, 5, 6]], \"f64\")\n"
        "b = tensor.desde_lista([[7, 8], [9, 10], [11, 12]], \"f64\")\n"
        "c = tensor.matmul(a, b)\n"
        "escribir(tensor.forma(c))\n"
        "escribir(tensor.leer(c, [0, 0]))\n"
        "escribir(tensor.leer(c, [0, 1]))\n"
        "escribir(tensor.leer(c, [1, 0]))\n"
        "escribir(tensor.leer(c, [1, 1]))\n"
        "escribir(tensor.suma_total(c))\n"
        "af = tensor.desde_lista([[1, 2], [3, 4]], \"f32\")\n"
        "cf = tensor.matmul(af, af)\n"
        "escribir(tensor.leer(cf, [1, 1]))\n",
        "[2, 2] 58 64 139 154 415 22",
    },
    {
        "tensor_errores_capturables",
        "incluir \"tensor\"\n"
        "intentar\n"
        "    tensor.sumar(tensor.ceros([2, 2], \"f64\"), tensor.ceros([3, 3], \"f64\"))\n"
        "atrapar (e)\n"
        "    escribir(\"broadcast\")\n"
        "fin\n"
        "intentar\n"
        "    tensor.matmul(tensor.ceros([2, 3], \"f64\"), tensor.ceros([2, 3], \"f64\"))\n"
        "atrapar (e)\n"
        "    escribir(\"matmul\")\n"
        "fin\n"
        "intentar\n"
        "    tensor.crear([2, 2], \"f16\")\n"
        "atrapar (e)\n"
        "    escribir(\"tipo\")\n"
        "fin\n"
        "t = tensor.ceros([2, 2], \"f64\")\n"
        "intentar\n"
        "    tensor.leer(t, [2, 0])\n"
        "atrapar (e)\n"
        "    escribir(\"rango\")\n"
        "fin\n"
        "escribir(tensor.leer(t, [1, 1]))\n",
        "broadcast matmul tipo rango 0",
    },
    {
        "tensor_direccion_ffi",
        "incluir \"tensor\"\n"
        "externo\n"
        "    funcion memset(p: puntero, v: entero32, n: natural64): puntero\n"
        "fin\n"
        "f = tensor.llena([2, 2], \"f32\", 3)\n"
        "p = tensor.direccion(f)\n"
        "escribir(tipo(p))\n"
        "inseguro\n"
        "    memset(p, 0, 4)\n"
        "fin\n"
        "escribir(tensor.leer(f, [0, 0]))\n"
        "escribir(tensor.leer(f, [1, 1]))\n",
        "puntero 0 3",
    },
    {
        "tensor_ia_rng_determinista",
        "incluir \"tensor\"\n"
        "incluir \"ia\"\n"
        "ia.semilla(123)\n"
        "t1 = tensor.aleatorio([2, 2], \"f64\")\n"
        "ia.semilla(123)\n"
        "t2 = tensor.aleatorio([2, 2], \"f64\")\n"
        "escribir(tensor.leer(t1, [1, 1]) == tensor.leer(t2, [1, 1]))\n"
        "escribir(ia.configurar_hilos(2))\n"
        "x = ia.aleatorio()\n"
        "escribir(x >= 0)\n"
        "escribir(x < 1)\n"
        "escribir(ia.aleatorio_normal(3, 0))\n",
        "cierto nulo cierto cierto 3",
    },
};

int main(int argc, char* argv[]) {
    return harness::ejecutar_main(argc, argv, CASOS, std::size(CASOS));
}
