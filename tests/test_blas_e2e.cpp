// test_blas_e2e.cpp — PLAN_IA.md (IA4): con LATINO_CON_BLAS=ON se verifica
// de punta a punta (backend C y LLVM, ver tests/CMakeLists.txt):
//   - tensor.matmul usa el camino CBLAS en operandos contiguos y cae al
//     kernel propio en vistas no contiguas,
//   - "externo enlazar \"openblas\"" permite llamar cblas_dgemm y
//     cblas_sgemm directo desde Latino con punteros de tensor.direccion,
//   - el tipo FFI real32 funciona como parámetro y retorno (cblas_sdot).

#include "test_harness.h"

static const harness::CasoTest CASOS[] = {
    {
        "blas_tensor_matmul_contiguo_y_vista",
        "incluir \"tensor\"\n"
        "a = tensor.desde_lista([[1, 2], [3, 4]], \"f64\")\n"
        "b = tensor.desde_lista([[5, 6], [7, 8]], \"f64\")\n"
        "c = tensor.matmul(a, b)\n"
        "escribir(tensor.leer(c, [0, 0]))\n"
        "escribir(tensor.leer(c, [1, 1]))\n"
        "at = tensor.transponer(a)\n"
        "d = tensor.matmul(at, b)\n"
        "escribir(tensor.leer(d, [0, 0]))\n"
        "escribir(tensor.leer(d, [0, 1]))\n"
        "intentar\n"
        "    tensor.matmul(tensor.ceros([2, 3], \"f64\"), tensor.ceros([2, 3], \"f64\"))\n"
        "atrapar (e)\n"
        "    escribir(\"error\")\n"
        "fin\n",
        "19 50 26 30 error",
    },
    {
        "blas_ffi_cblas_dgemm",
        "incluir \"tensor\"\n"
        "externo enlazar \"openblas\"\n"
        "    funcion cblas_dgemm(orden: entero32, transa: entero32, transb: entero32,\n"
        "                        m: entero32, n: entero32, k: entero32,\n"
        "                        alfa: numero, a: puntero, lda: entero32,\n"
        "                        b: puntero, ldb: entero32,\n"
        "                        beta: numero, c: puntero, ldc: entero32)\n"
        "fin\n"
        "a = tensor.desde_lista([[1, 2], [3, 4]], \"f64\")\n"
        "b = tensor.desde_lista([[5, 6], [7, 8]], \"f64\")\n"
        "c = tensor.ceros([2, 2], \"f64\")\n"
        "inseguro\n"
        "    cblas_dgemm(101, 111, 111, 2, 2, 2, 1.0,\n"
        "                tensor.direccion(a), 2, tensor.direccion(b), 2,\n"
        "                0.0, tensor.direccion(c), 2)\n"
        "fin\n"
        "escribir(tensor.leer(c, [0, 0]))\n"
        "escribir(tensor.leer(c, [0, 1]))\n"
        "escribir(tensor.leer(c, [1, 1]))\n"
        "escribir(tensor.suma_total(c))\n",
        "19 22 50 134",
    },
    {
        "blas_ffi_cblas_sgemm_y_sdot_real32",
        "incluir \"tensor\"\n"
        "externo enlazar \"openblas\"\n"
        "    funcion cblas_sgemm(orden: entero32, transa: entero32, transb: entero32,\n"
        "                        m: entero32, n: entero32, k: entero32,\n"
        "                        alfa: real32, a: puntero, lda: entero32,\n"
        "                        b: puntero, ldb: entero32,\n"
        "                        beta: real32, c: puntero, ldc: entero32)\n"
        "    funcion cblas_sdot(n: entero32, x: puntero, incx: entero32,\n"
        "                       y: puntero, incy: entero32): real32\n"
        "fin\n"
        "a = tensor.desde_lista([[1, 2], [3, 4]], \"f32\")\n"
        "c = tensor.ceros([2, 2], \"f32\")\n"
        "inseguro\n"
        "    cblas_sgemm(101, 111, 111, 2, 2, 2, 1.0,\n"
        "                tensor.direccion(a), 2, tensor.direccion(a), 2,\n"
        "                0.0, tensor.direccion(c), 2)\n"
        "fin\n"
        "escribir(tensor.leer(c, [0, 0]))\n"
        "escribir(tensor.leer(c, [1, 1]))\n"
        "x = tensor.desde_lista([1, 2, 3], \"f32\")\n"
        "y = tensor.desde_lista([4, 5, 6], \"f32\")\n"
        "inseguro\n"
        "    escribir(cblas_sdot(3, tensor.direccion(x), 1,\n"
        "                        tensor.direccion(y), 1))\n"
        "fin\n",
        "7 22 32",
    },
};

int main(int argc, char* argv[]) {
    return harness::ejecutar_main(argc, argv, CASOS, std::size(CASOS));
}
