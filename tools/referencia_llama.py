#!/usr/bin/env python3
"""Referencia offline para el fixture GGUF de IA10 (PLAN_IA.md).

NO se ejecuta en CI. Genera una sola vez los archivos versionados:

    ejemplos/datos/llama_tiny.gguf
    ejemplos/datos/llama_ref.txt

El modelo diminuto tiene arquitectura Llama (2 capas, D=64, H=4 cabezas de
consulta, Hkv=2 cabezas KV -> GQA, F=128, Lmax=32, n_rot=16, base RoPE
10000) y vocabulario de 264 tokens:

    0 <unk>
    1 <s>
    2 </s>
    3..258 <0x00>..<0xFF>          (tokens byte para el fallback del tokenizer)
    259 ▁
    260 ▁hola
    261 ▁mundo
    262 hola
    263 mundo

Los tensores usan todos los tipos soportados por el lector GGUF v3 de
`runtime/libs/serializacion.c`: F32, F16, Q8_0 y Q4_0. La cuantizacion Q8_0
escala por bloque de 32 elementos con un fp16 y 32 int8 (34 bytes/bloque);
Q4_0 usa un fp16 y 16 bytes con nibbles (18 bytes/bloque): los 16 nibbles
bajos son los primeros 16 elementos del bloque y los altos los siguientes
16, con valor (nibble - 8) * escala. Las dimensiones `ne` de GGUF se
escriben en orden inverso a la forma row-major (ne=[in, out] -> forma
[out, in]).

La arquitectura Llama de referencia (la misma de `biblioteca/ia/llama.lat`):

    x = embedding_tokens[ids]                        # sin embedding posicional
    por capa:
        h = RMSNorm(x, attn_norm)
        q = h @ Wq^T, k = h @ Wk^T, v = h @ Wv^T
        q = RoPE(q, pos, H), k = RoPE(k, pos, Hkv)    # pares (2j, 2j+1)
        a = atencion_causal_GQA(q, k, v, H, Hkv)
        x = x + a @ Wo^T
        h = RMSNorm(x, ffn_norm)
        g = silu(h @ Wgate^T) * (h @ Wup^T)          # SwiGLU
        x = x + g @ Wdown^T
    logits = RMSNorm(x, output_norm)[-1] @ output^T

RoPE (modo 0 de GGUF/Llama): para j en [0, n_rot/2):
    theta = pos * base ** (-2*j / n_rot)
    y[2j]   = x[2j]*cos(theta) - x[2j+1]*sin(theta)
    y[2j+1] = x[2j]*sin(theta) + x[2j+1]*cos(theta)
El resto de dimensiones por cabeza quedan sin rotar. La atencion divide en
H cabezas de tamano hd=D/H; el grupo GQA de la cabeza h es
kv = h // (H / Hkv); escala 1/sqrt(hd), mascara causal y softmax.

El tokenizador del subconjunto es un SPM simplificado: se reemplazan los
espacios ASCII por '▁' (sin prefijo adicional), se toma el token mas largo
del vocabulario que coincide en cada posicion (excluyendo los tokens byte
<0xHH>) y, si no hay coincidencia, se emite el token byte <0xHH> del primer
byte. La detokenizacion reemplaza '▁' por espacio, convierte <0xHH> en su
byte y valida el UTF-8 resultante.

La referencia lee de vuelta el GGUF generado (con la misma decuantizacion)
y calcula logits, token greedy, generacion greedy, y tokenizaciones de
ejemplo. Los calculos de referencia usan Python double sobre los pesos
decuantizados a f32; el runtime usa aritmetica f32, por eso las pruebas
comparan logits con tolerancia.

Uso:
    python tools/referencia_llama.py
"""

from __future__ import annotations

import math
import random
import struct
from pathlib import Path

RAIZ = Path(__file__).resolve().parent.parent
DATOS = RAIZ / "ejemplos" / "datos"

# ---------------------------------------------------------------------------
# Hiperparametros del fixture
# ---------------------------------------------------------------------------

V = 264
D = 64
H = 4
HKV = 2
HD = D // H
DKV = HKV * HD
CAPAS = 2
F = 128
LMAX = 32
EPS = 1e-5
N_ROT = 16
BASE_ROPE = 10000.0
ALINEACION = 32

TT_F32 = 0
TT_F16 = 1
TT_Q4_0 = 2
TT_Q8_0 = 8

METATYPE_UINT32 = 4
METATYPE_FLOAT32 = 6
METATYPE_BOOL = 7
METATYPE_STRING = 8
METATYPE_ARRAY = 9


# ---------------------------------------------------------------------------
# GGUF v3: escritura
# ---------------------------------------------------------------------------

def gguf_str(s: str) -> bytes:
    b = s.encode("utf-8")
    return struct.pack("<Q", len(b)) + b


def kv_str(clave: str, valor: str) -> bytes:
    return gguf_str(clave) + struct.pack("<I", METATYPE_STRING) + gguf_str(valor)


def kv_u32(clave: str, valor: int) -> bytes:
    return gguf_str(clave) + struct.pack("<II", METATYPE_UINT32, valor)


def kv_f32(clave: str, valor: float) -> bytes:
    return gguf_str(clave) + struct.pack("<If", METATYPE_FLOAT32, valor)


def kv_bool(clave: str, valor: bool) -> bytes:
    return gguf_str(clave) + struct.pack("<IB", METATYPE_BOOL, 1 if valor else 0)


def kv_array_str(clave: str, valores) -> bytes:
    out = bytearray(gguf_str(clave))
    out += struct.pack("<IIQ", METATYPE_ARRAY, METATYPE_STRING, len(valores))
    for v in valores:
        out += gguf_str(v)
    return bytes(out)


def kv_array_f32(clave: str, valores) -> bytes:
    out = bytearray(gguf_str(clave))
    out += struct.pack("<IIQ", METATYPE_ARRAY, METATYPE_FLOAT32, len(valores))
    for v in valores:
        out += struct.pack("<f", v)
    return bytes(out)


def f16_redondear(x: float) -> float:
    return struct.unpack("<e", struct.pack("<e", x))[0]


def cuantizar_q8_0(valores) -> bytes:
    assert len(valores) % 32 == 0
    out = bytearray()
    for base in range(0, len(valores), 32):
        bloque = valores[base:base + 32]
        amax = max(abs(x) for x in bloque)
        d = f16_redondear(amax / 127.0)
        inv = (1.0 / d) if d != 0.0 else 0.0
        out += struct.pack("<e", d)
        qs = []
        for x in bloque:
            q = int(round(x * inv))
            q = max(-127, min(127, q))
            qs.append(q)
        out += struct.pack("<32b", *qs)
    return bytes(out)


def cuantizar_q4_0(valores) -> bytes:
    assert len(valores) % 32 == 0
    out = bytearray()
    for base in range(0, len(valores), 32):
        bloque = valores[base:base + 32]
        amax = max(abs(x) for x in bloque)
        d = f16_redondear(amax / 7.0)
        inv = (1.0 / d) if d != 0.0 else 0.0
        niveles = []
        for x in bloque:
            q = int(round(x * inv))
            q = max(-8, min(7, q))
            niveles.append(q + 8)
        out += struct.pack("<e", d)
        qs = bytearray(16)
        for j in range(16):
            qs[j] = (niveles[j] & 0x0F) | ((niveles[j + 16] << 4) & 0xF0)
        out += bytes(qs)
    return bytes(out)


def serializar_tensor(dtype: str, valores) -> bytes:
    if dtype == "F32":
        return struct.pack(f"<{len(valores)}f", *valores)
    if dtype == "F16":
        return struct.pack(f"<{len(valores)}e", *valores)
    if dtype == "Q8_0":
        return cuantizar_q8_0(valores)
    if dtype == "Q4_0":
        return cuantizar_q4_0(valores)
    raise ValueError(dtype)


def tipo_ggml(dtype: str) -> int:
    return {"F32": TT_F32, "F16": TT_F16, "Q4_0": TT_Q4_0, "Q8_0": TT_Q8_0}[dtype]


def escribir_gguf(ruta: Path, metadatos, tensores):
    """`tensores`: lista de (nombre, dtype, forma_logica, valores_planos)."""
    datos = []
    for nombre, dtype, forma, valores in tensores:
        assert math.prod(forma) == len(valores), nombre
        crudo = serializar_tensor(dtype, valores)
        datos.append((nombre, dtype, forma, crudo))

    # Calcula offsets relativos al inicio de la seccion de datos (alineados).
    infos = []
    cursor = 0
    for nombre, dtype, forma, crudo in datos:
        infos.append((nombre, dtype, forma, crudo, cursor))
        cursor += len(crudo)
        resto = cursor % ALINEACION
        if resto:
            cursor += ALINEACION - resto

    out = bytearray()
    out += b"GGUF"
    out += struct.pack("<IQQ", 3, len(infos), len(metadatos))
    for clave, valor in metadatos:
        out += valor
    for nombre, dtype, forma, crudo, offset in infos:
        out += gguf_str(nombre)
        ne = list(reversed(forma))
        out += struct.pack("<I", len(ne))
        for dim in ne:
            out += struct.pack("<Q", dim)
        out += struct.pack("<IQ", tipo_ggml(dtype), offset)
    resto = len(out) % ALINEACION
    if resto:
        out += b"\x00" * (ALINEACION - resto)
    assert len(out) % ALINEACION == 0
    inicio_datos = len(out)
    for nombre, dtype, forma, crudo, offset in infos:
        # Los offsets son relativos al inicio de la seccion de datos y ya
        # incluyen el relleno de alineacion entre tensores.
        assert len(out) - inicio_datos == offset, (nombre, len(out) - inicio_datos, offset)
        out += crudo
        resto = len(crudo) % ALINEACION
        if resto:
            out += b"\x00" * (ALINEACION - resto)

    ruta.parent.mkdir(parents=True, exist_ok=True)
    with open(ruta, "wb") as f:
        f.write(out)
    return ruta


# ---------------------------------------------------------------------------
# GGUF v3: lectura (referencia de la decuantizacion del runtime)
# ---------------------------------------------------------------------------

def leer_gguf(ruta: Path):
    raw = ruta.read_bytes()
    pos = 0

    def leer(fmt):
        nonlocal pos
        tam = struct.calcsize(fmt)
        vals = struct.unpack_from(fmt, raw, pos)
        pos += tam
        return vals[0] if len(vals) == 1 else vals

    def leer_str():
        nonlocal pos
        n = leer("<Q")
        b = raw[pos:pos + n]
        pos += n
        return b.decode("utf-8")

    magic = raw[:4]
    pos = 4
    assert magic == b"GGUF", magic
    version, n_tens, n_meta = leer("<IQQ")
    assert version == 3

    def leer_valor(tipo):
        nonlocal pos
        if tipo == 0:
            return leer("<B")
        if tipo == 1:
            return leer("<b")
        if tipo == 2:
            return leer("<H")
        if tipo == 3:
            return leer("<h")
        if tipo == 4:
            return leer("<I")
        if tipo == 5:
            return leer("<i")
        if tipo == 6:
            return leer("<f")
        if tipo == 7:
            return bool(leer("<B"))
        if tipo == 8:
            return leer_str()
        if tipo == 9:
            elem = leer("<I")
            n = leer("<Q")
            return [leer_valor(elem) for _ in range(n)]
        if tipo == 10:
            return leer("<Q")
        if tipo == 11:
            return leer("<q")
        if tipo == 12:
            return leer("<d")
        raise ValueError(f"tipo de metadato {tipo}")

    metas = {}
    for _ in range(n_meta):
        clave = leer_str()
        tipo = leer("<I")
        metas[clave] = leer_valor(tipo)

    alineacion = int(metas.get("general.alignment", 32))
    infos = []
    for _ in range(n_tens):
        nombre = leer_str()
        ndim = leer("<I")
        ne = [leer("<Q") for _ in range(ndim)]
        gtype = leer("<I")
        offset = leer("<Q")
        infos.append((nombre, gtype, ne, offset))

    while pos % alineacion:
        pos += 1
    data_start = pos

    nombres_tipo = {0: "F32", 1: "F16", 2: "Q4_0", 8: "Q8_0"}
    tensores = {}
    cuantizacion = {}
    for nombre, gtype, ne, offset in infos:
        numel = math.prod(ne)
        base = data_start + offset
        if gtype == 0:
            vals = list(struct.unpack_from(f"<{numel}f", raw, base))
            bytes_usados = numel * 4
        elif gtype == 1:
            vals = list(struct.unpack_from(f"<{numel}e", raw, base))
            vals = [f16_redondear(v) for v in vals]
            bytes_usados = numel * 2
        elif gtype == 8:
            assert numel % 32 == 0
            vals = []
            for b in range(numel // 32):
                off = base + b * 34
                d = struct.unpack_from("<e", raw, off)[0]
                qs = struct.unpack_from("<32b", raw, off + 2)
                vals.extend((q * d) for q in qs)
            bytes_usados = (numel // 32) * 34
        elif gtype == 2:
            assert numel % 32 == 0
            vals = []
            for b in range(numel // 32):
                off = base + b * 18
                d = struct.unpack_from("<e", raw, off)[0]
                qs = raw[off + 2:off + 18]
                for j in range(16):
                    vals.append(((qs[j] & 0x0F) - 8) * d)
                for j in range(16):
                    vals.append(((qs[j] >> 4) - 8) * d)
            bytes_usados = (numel // 32) * 18
        else:
            raise ValueError(f"tipo ggml {gtype}")
        assert base + bytes_usados <= len(raw)
        forma = list(reversed(ne))
        tensores[nombre] = (forma, vals)
        cuantizacion[nombre] = nombres_tipo[gtype]

    return metas, tensores, cuantizacion


# ---------------------------------------------------------------------------
# Algebra de referencia (listas de Python; modelo diminuto)
# ---------------------------------------------------------------------------

def a_matriz(forma_vals):
    forma, vals = forma_vals
    if len(forma) == 1:
        return list(vals)
    assert len(forma) == 2, forma
    filas, cols = forma
    return [list(vals[i * cols:(i + 1) * cols]) for i in range(filas)]


def matriz_aleatoria(rng, filas, cols, escala=0.2):
    return [round(rng.uniform(-escala, escala), 6) for _ in range(filas * cols)]


def norm_aleatoria(rng, n):
    return [round(1.0 + rng.uniform(-0.15, 0.15), 6) for _ in range(n)]


def rmsnorm(x, peso, eps):
    out = []
    for fila in x:
        ms = sum(v * v for v in fila) / len(fila)
        inv = 1.0 / math.sqrt(ms + eps)
        out.append([fila[j] * inv * peso[j] for j in range(len(fila))])
    return out


def linear(x, w):
    """x [L, in] @ w^T con w [out, in] -> [L, out]."""
    out = []
    for fila in x:
        salida = []
        for wf in w:
            acc = 0.0
            for k in range(len(fila)):
                acc += fila[k] * wf[k]
            salida.append(acc)
        out.append(salida)
    return out


def silu(v):
    return v / (1.0 + math.exp(-v))


def rope(x, pos_inicio, cabezas, n_rot, base):
    L = len(x)
    ancho = len(x[0])
    hd = ancho // cabezas
    out = [list(fila) for fila in x]
    for i in range(L):
        pos = pos_inicio + i
        for h in range(cabezas):
            off = h * hd
            for j in range(n_rot // 2):
                theta = pos * (base ** (-2.0 * j / n_rot))
                c = math.cos(theta)
                s = math.sin(theta)
                x0 = out[i][off + 2 * j]
                x1 = out[i][off + 2 * j + 1]
                out[i][off + 2 * j] = x0 * c - x1 * s
                out[i][off + 2 * j + 1] = x0 * s + x1 * c
    return out


def atencion_gqa(q, k, v, cabezas, cabezas_kv):
    L = len(q)
    hd = len(q[0]) // cabezas
    dkv = len(k[0])
    rep = cabezas // cabezas_kv
    escala = 1.0 / math.sqrt(hd)
    salida = [[0.0] * (cabezas * hd) for _ in range(L)]
    for i in range(L):
        for h in range(cabezas):
            kvh = h // rep
            bq = h * hd
            bk = kvh * hd
            scores = []
            for j in range(i + 1):
                acc = 0.0
                for d in range(hd):
                    acc += q[i][bq + d] * k[j][bk + d]
                scores.append(acc * escala)
            maximo = max(scores)
            exps = [math.exp(s - maximo) for s in scores]
            suma = sum(exps)
            probs = [e / suma for e in exps]
            for d in range(hd):
                acc = 0.0
                for j in range(i + 1):
                    acc += probs[j] * v[j][bk + d]
                salida[i][bq + d] = acc
    return salida


def forward(tensores, capas, ids):
    embed = a_matriz(tensores["token_embd.weight"])
    output_norm = a_matriz(tensores["output_norm.weight"])
    output = a_matriz(tensores["output.weight"])
    x = [list(embed[t]) for t in ids]
    for i in range(capas):
        p = f"blk.{i}."
        attn_norm = a_matriz(tensores[p + "attn_norm.weight"])
        ffn_norm = a_matriz(tensores[p + "ffn_norm.weight"])
        wq = a_matriz(tensores[p + "attn_q.weight"])
        wk = a_matriz(tensores[p + "attn_k.weight"])
        wv = a_matriz(tensores[p + "attn_v.weight"])
        wo = a_matriz(tensores[p + "attn_output.weight"])
        wgate = a_matriz(tensores[p + "ffn_gate.weight"])
        wup = a_matriz(tensores[p + "ffn_up.weight"])
        wdown = a_matriz(tensores[p + "ffn_down.weight"])

        h = rmsnorm(x, attn_norm, EPS)
        q = rope(linear(h, wq), 0, H, N_ROT, BASE_ROPE)
        k = rope(linear(h, wk), 0, HKV, N_ROT, BASE_ROPE)
        v = linear(h, wv)
        a = atencion_gqa(q, k, v, H, HKV)
        a = linear(a, wo)
        x = [[x[f][j] + a[f][j] for j in range(D)] for f in range(len(ids))]

        h = rmsnorm(x, ffn_norm, EPS)
        gate = linear(h, wgate)
        up = linear(h, wup)
        g = [[silu(gate[f][j]) * up[f][j] for j in range(F)] for f in range(len(ids))]
        down = linear(g, wdown)
        x = [[x[f][j] + down[f][j] for j in range(D)] for f in range(len(ids))]
    x = rmsnorm(x, output_norm, EPS)
    return linear([x[-1]], output)[0]


# ---------------------------------------------------------------------------
# Tokenizador de referencia (mismo algoritmo que llama.lat)
# ---------------------------------------------------------------------------

def es_token_byte(tok: str):
    if len(tok) != 6 or not tok.startswith("<0x") or not tok.endswith(">"):
        return None
    try:
        return int(tok[3:5], 16)
    except ValueError:
        return None


def preparar_indice(tokens):
    por_texto = {}
    por_byte = [-1] * 256
    max_len = 0
    for i, tok in enumerate(tokens):
        b = es_token_byte(tok)
        if b is not None:
            if por_byte[b] == -1:
                por_byte[b] = i
            continue
        if len(tok) == 0:
            continue
        if tok not in por_texto:
            por_texto[tok] = i
        max_len = max(max_len, len(tok.encode("utf-8")))
    return por_texto, por_byte, max_len


def tokenizar(tokens, texto):
    por_texto, por_byte, max_len = preparar_indice(tokens)
    norm = texto.replace(" ", "▁").encode("utf-8")
    i = 0
    ids = []
    n = len(norm)
    while i < n:
        hallado = False
        l = min(max_len, n - i)
        while l >= 1:
            sub = norm[i:i + l]
            try:
                clave = sub.decode("utf-8")
            except UnicodeDecodeError:
                clave = None
            if clave is not None and clave in por_texto:
                ids.append(por_texto[clave])
                i += l
                hallado = True
                break
            l -= 1
        if not hallado:
            b = norm[i]
            if por_byte[b] < 0:
                raise ValueError(f"sin token byte para 0x{b:02x}")
            ids.append(por_byte[b])
            i += 1
    return ids


def detokenizar(tokens, ids):
    out = bytearray()
    for i in ids:
        tok = tokens[i]
        b = es_token_byte(tok)
        if b is not None:
            out.append(b)
        else:
            out += tok.replace("▁", " ").encode("utf-8")
    return out.decode("utf-8")


def main():
    rng = random.Random(20261010)

    tokens = ["<unk>", "<s>", "</s>"]
    tokens += [f"<0x{b:02x}>" for b in range(256)]
    tokens += ["▁", "▁hola", "▁mundo", "hola", "mundo"]
    assert len(tokens) == V
    assert tokens[259] == "▁" and tokens[260] == "▁hola"
    assert tokens[261] == "▁mundo" and tokens[262] == "hola" and tokens[263] == "mundo"

    metadatos = [
        ("general.architecture", kv_str("general.architecture", "llama")),
        ("general.name", kv_str("general.name", "latino-ia10-llama-tiny")),
        ("general.alignment", kv_u32("general.alignment", ALINEACION)),
        ("llama.vocab_size", kv_u32("llama.vocab_size", V)),
        ("llama.embedding_length", kv_u32("llama.embedding_length", D)),
        ("llama.block_count", kv_u32("llama.block_count", CAPAS)),
        ("llama.attention.head_count", kv_u32("llama.attention.head_count", H)),
        ("llama.attention.head_count_kv", kv_u32("llama.attention.head_count_kv", HKV)),
        ("llama.feed_forward_length", kv_u32("llama.feed_forward_length", F)),
        ("llama.context_length", kv_u32("llama.context_length", LMAX)),
        ("llama.attention.layer_norm_rms_epsilon", kv_f32(
            "llama.attention.layer_norm_rms_epsilon", EPS)),
        ("llama.rope.dimension_count", kv_u32("llama.rope.dimension_count", N_ROT)),
        ("llama.rope.freq_base", kv_f32("llama.rope.freq_base", BASE_ROPE)),
        ("tokenizer.ggml.model", kv_str("tokenizer.ggml.model", "llama")),
        ("tokenizer.ggml.tokens", kv_array_str("tokenizer.ggml.tokens", tokens)),
        ("tokenizer.ggml.scores", kv_array_f32("tokenizer.ggml.scores", [0.0] * V)),
        ("tokenizer.ggml.bos_token_id", kv_u32("tokenizer.ggml.bos_token_id", 1)),
        ("tokenizer.ggml.eos_token_id", kv_u32("tokenizer.ggml.eos_token_id", 2)),
        ("tokenizer.ggml.add_bos_token", kv_bool("tokenizer.ggml.add_bos_token", True)),
    ]

    tensores = []
    tensores.append(("token_embd.weight", "F16", [V, D],
                     matriz_aleatoria(rng, V, D, 0.2)))
    tensores.append(("output_norm.weight", "F32", [D], norm_aleatoria(rng, D)))
    tensores.append(("output.weight", "Q8_0", [V, D],
                     matriz_aleatoria(rng, V, D, 0.2)))
    for i in range(CAPAS):
        p = f"blk.{i}."
        tensores.append((p + "attn_norm.weight", "F32", [D], norm_aleatoria(rng, D)))
        tensores.append((p + "ffn_norm.weight", "F32", [D], norm_aleatoria(rng, D)))
        tensores.append((p + "attn_q.weight", "Q4_0" if i == 0 else "Q8_0",
                         [D, D], matriz_aleatoria(rng, D, D, 0.2)))
        tensores.append((p + "attn_k.weight", "Q8_0",
                         [DKV, D], matriz_aleatoria(rng, DKV, D, 0.2)))
        tensores.append((p + "attn_v.weight", "F16" if i == 0 else "Q8_0",
                         [DKV, D], matriz_aleatoria(rng, DKV, D, 0.2)))
        tensores.append((p + "attn_output.weight", "F32" if i == 0 else "Q4_0",
                         [D, D], matriz_aleatoria(rng, D, D, 0.2)))
        tensores.append((p + "ffn_gate.weight", "Q8_0" if i == 0 else "Q4_0",
                         [F, D], matriz_aleatoria(rng, F, D, 0.2)))
        tensores.append((p + "ffn_up.weight", "Q4_0" if i == 0 else "Q8_0",
                         [F, D], matriz_aleatoria(rng, F, D, 0.2)))
        tensores.append((p + "ffn_down.weight", "F16" if i == 0 else "Q8_0",
                         [D, F], matriz_aleatoria(rng, D, F, 0.2)))

    ruta_gguf = DATOS / "llama_tiny.gguf"
    escribir_gguf(ruta_gguf, metadatos, tensores)

    # Referencia: leer de vuelta el archivo recien escrito.
    metas, tens_leidos, cuant = leer_gguf(ruta_gguf)
    assert metas["general.architecture"] == "llama"
    assert metas["llama.vocab_size"] == V
    assert tens_leidos["token_embd.weight"][0] == [V, D]
    assert cuant["token_embd.weight"] == "F16"
    assert cuant["blk.0.attn_q.weight"] == "Q4_0"
    assert cuant["output.weight"] == "Q8_0"

    prompt = [1, 262, 261]  # <s> "hola mundo"
    logits = forward(tens_leidos, CAPAS, prompt)
    orden = sorted(range(V), key=lambda i: logits[i], reverse=True)
    greedy = orden[0]
    if logits[orden[0]] - logits[orden[1]] < 0.002:
        raise RuntimeError("margen greedy demasiado estrecho; ajustar pesos")

    generacion = list(prompt)
    for paso in range(6):
        lg = forward(tens_leidos, CAPAS, generacion)
        orden_paso = sorted(range(V), key=lambda i: lg[i], reverse=True)
        margen = lg[orden_paso[0]] - lg[orden_paso[1]]
        if margen < 0.002:
            raise RuntimeError(f"margen greedy estrecho en paso {paso}: {margen}")
        generacion.append(orden_paso[0])

    tok_hola = tokenizar(tokens, "hola mundo")
    tok_mundo = tokenizar(tokens, "mundo hola")
    tok_doble = tokenizar(tokens, "hola  mundo")
    tok_bytes = tokenizar(tokens, "hola!")
    tok_espacio = tokenizar(tokens, " hola")
    tok_cafe = tokenizar(tokens, "café")
    assert tok_hola == [262, 261], tok_hola
    assert tok_mundo == [263, 260], tok_mundo
    assert tok_doble == [262, 259, 261], tok_doble
    assert tok_bytes == [262, 36], tok_bytes
    assert tok_espacio == [260], tok_espacio
    assert tok_cafe == [102, 100, 105, 198, 172], tok_cafe
    assert detokenizar(tokens, tok_hola) == "hola mundo"
    assert detokenizar(tokens, tok_mundo) == "mundo hola"
    assert detokenizar(tokens, tok_doble) == "hola  mundo"
    assert detokenizar(tokens, tok_bytes) == "hola!"
    assert detokenizar(tokens, tok_espacio) == " hola"
    assert detokenizar(tokens, tok_cafe) == "café"

    ref = []
    ref.append("modelo llama_tiny.gguf")
    ref.append("version 3")
    ref.append(f"alineacion {ALINEACION}")
    ref.append("arquitectura llama")
    ref.append(f"vocabulario {V}")
    ref.append(f"dimension {D}")
    ref.append(f"cabezas {H}")
    ref.append(f"cabezas_kv {HKV}")
    ref.append(f"capas {CAPAS}")
    ref.append(f"oculta {F}")
    ref.append(f"longitud_maxima {LMAX}")
    ref.append(f"n_rot {N_ROT}")
    ref.append(f"base_rope {BASE_ROPE:.1f}")
    ref.append(f"eps {EPS:.10g}")
    ref.append("bos 1")
    ref.append("eos 2")
    ref.append("tokens " + " ".join(str(x) for x in prompt))
    ref.append("logits " + " ".join(f"{x:.10f}" for x in logits))
    ref.append(f"greedy {greedy}")
    ref.append("generacion " + " ".join(str(x) for x in generacion))
    ref.append("token_hola " + " ".join(str(x) for x in tok_hola))
    ref.append("token_mundo " + " ".join(str(x) for x in tok_mundo))
    ref.append("token_doble " + " ".join(str(x) for x in tok_doble))
    ref.append("token_bytes " + " ".join(str(x) for x in tok_bytes))
    ref.append("token_espacio " + " ".join(str(x) for x in tok_espacio))
    ref.append("token_cafe " + " ".join(str(x) for x in tok_cafe))
    ruta_ref = DATOS / "llama_ref.txt"
    ruta_ref.write_text("\n".join(ref) + "\n", encoding="utf-8")

    print(f"escrito {ruta_gguf} ({ruta_gguf.stat().st_size} bytes)")
    print(f"escrito {ruta_ref}")
    print(f"greedy={greedy} margen={logits[orden[0]] - logits[orden[1]]:.6f}")
    print("generacion=" + " ".join(str(x) for x in generacion))
    print("token_hola=" + " ".join(str(x) for x in tok_hola))


if __name__ == "__main__":
    main()
