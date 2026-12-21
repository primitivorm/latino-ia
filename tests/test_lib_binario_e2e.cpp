// test_lib_binario_e2e.cpp — PLAN_IA.md (IA2): librería nativa `binario`
// compilada y ejecutada de punta a punta con el binario 'latino' real
// (backend C y variante _llvm registrada por tests/CMakeLists.txt).

#include "test_harness.h"

static const harness::CasoTest CASOS[] = {
    {
        "binario_archivo_roundtrip",
        "incluir \"binario\"\n"
        "b = binario.crear(6)\n"
        "binario.escribir_u8(b, 0, 0)\n"
        "binario.escribir_u8(b, 1, 65)\n"
        "binario.escribir_u8(b, 2, 0)\n"
        "binario.escribir_u8(b, 3, 255)\n"
        "binario.escribir_u16(b, 4, 4660)\n"
        "binario.escribir(\"_bint_e2e_rt.bin\", b)\n"
        "c = binario.leer(\"_bint_e2e_rt.bin\")\n"
        "escribir(binario.tamanio(c))\n"
        "escribir(binario.leer_u8(c, 0))\n"
        "escribir(binario.leer_u8(c, 1))\n"
        "escribir(binario.leer_u8(c, 2))\n"
        "escribir(binario.leer_u8(c, 3))\n"
        "escribir(binario.leer_u16(c, 4))\n"
        "m = binario.mapear(\"_bint_e2e_rt.bin\")\n"
        "escribir(binario.tamanio(m))\n"
        "escribir(binario.leer_u8(m, 3))\n"
        "escribir(binario.leer_u16(m, 4))\n"
        "incluir \"archivo\"\n"
        "archivo.borrar(\"_bint_e2e_rt.bin\")\n",
        "6 0 65 0 255 4660 6 255 4660",
    },
    {
        "binario_vistas_y_copia",
        "incluir \"binario\"\n"
        "b = binario.crear(8)\n"
        "binario.escribir_u32(b, 0, 16909060)\n"
        "v = binario.rebanar(b, 1, 3)\n"
        "escribir(binario.tamanio(v))\n"
        "escribir(binario.leer_u8(v, 0))\n"
        "binario.escribir_u8(v, 1, 99)\n"
        "escribir(binario.leer_u8(b, 2))\n"
        "c = binario.copiar(b)\n"
        "binario.escribir_u8(c, 2, 7)\n"
        "escribir(binario.leer_u8(b, 2))\n"
        "escribir(binario.leer_u8(c, 2))\n",
        "3 3 99 99 7",
    },
    {
        "binario_le_y_tipo",
        "incluir \"binario\"\n"
        "b = binario.crear(16)\n"
        "binario.escribir_i32(b, 0, -123456)\n"
        "binario.escribir_f32(b, 4, 1.5)\n"
        "binario.escribir_f64(b, 8, -2.25)\n"
        "escribir(binario.leer_i32(b, 0))\n"
        "escribir(binario.leer_f32(b, 4))\n"
        "escribir(binario.leer_f64(b, 8))\n"
        "escribir(tipo(b))\n"
        "escribir(binario.tamanio(b))\n",
        "-123456 1.5 -2.25 bytes 16",
    },
    {
        "binario_utf8_acotado",
        "incluir \"binario\"\n"
        "s = \"hola mundo\"\n"
        "b = binario.desde_cadena(s)\n"
        "escribir(binario.a_cadena(b, 5, 5))\n"
        "d = binario.direccion(b)\n"
        "escribir(tipo(d))\n",
        "mundo puntero",
    },
    {
        "binario_errores_capturables",
        "incluir \"binario\"\n"
        "b = binario.crear(4)\n"
        "intentar\n"
        "    binario.leer_u32(b, 1)\n"
        "atrapar (e)\n"
        "    escribir(\"rango\")\n"
        "fin\n"
        "intentar\n"
        "    binario.rebanar(b, 2, 3)\n"
        "atrapar (e)\n"
        "    escribir(\"rebanada\")\n"
        "fin\n"
        "intentar\n"
        "    binario.escribir_i32(b, 0, 2147483648)\n"
        "atrapar (e)\n"
        "    escribir(\"valor\")\n"
        "fin\n"
        "binario.escribir_u8(b, 0, 200)\n"
        "escribir(binario.leer_u8(b, 0))\n",
        "rango rebanada valor 200",
    },
    {
        "binario_error_utf8",
        "incluir \"binario\"\n"
        "b = binario.crear(2)\n"
        "binario.escribir_u8(b, 0, 195)\n"
        "binario.escribir_u8(b, 1, 161)\n"
        "intentar\n"
        "    binario.a_cadena(b, 0, 1)\n"
        "atrapar (e)\n"
        "    escribir(\"utf8\")\n"
        "fin\n"
        "escribir(binario.a_cadena(b, 0, 2))\n",
        "utf8 \xC3\xA1",
    },
};

int main(int argc, char* argv[]) {
    return harness::ejecutar_main(argc, argv, CASOS, std::size(CASOS));
}
