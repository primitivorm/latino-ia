#!/usr/bin/env python3
"""Referencia offline para los fixtures de IA8 (PLAN_IA.md).

NO se ejecuta en CI. Genera una sola vez los archivos versionados:

    ejemplos/datos/ia_transformer.ckpt
    ejemplos/datos/ia_transformer_rmsnorm.ckpt
    ejemplos/datos/ia_transformer_ref.txt

y sirve como documentacion ejecutable de la arquitectura que implementa
`biblioteca/ia/transformer.lat`:

  x = embedding_tokens[ids] + embedding_posicion[pos : pos + L]
  por capa (pre-norm):
      xn = norm1(x)                         # LayerNorm o RMSNorm
      q, k, v = xn @ Wq, xn @ Wk, xn @ Wv
      a = atencion_causal_multicabeza(q, k, v, cabezas)
      x = x + a @ Wo
      x = x + activar(norm2(x) @ W1) @ W2
  logits = norm_final(x)[-1] @ cabeza       # solo el ultimo token

LayerNorm usa media/varianza poblacional sobre el ultimo eje con `eps` y
aplica peso + sesgo; RMSNorm usa `x / sqrt(media(x^2) + eps) * peso`.
La atencion divide en `cabezas` bloques contiguos de tamano D/cabezas, escala
los productos punto por 1/sqrt(D/cabezas), enmascara causalmente y promedia
`v` con softmax. El checkpoint es LATCKPT v1 (little-endian): cabecera de 24
bytes (magic "LATCKPT\\0", version u32=1, flags u32=0, longitud JSON u64) +
JSON alineado a 8 bytes + payload de tensores en el orden de la cabecera.

Uso:
    python tools/referencia_transformer.py
"""

from __future__ import annotations

import json
import math
import random
import struct
from pathlib import Path

RAIZ = Path(__file__).resolve().parent.parent
DATOS = RAIZ / "ejemplos" / "datos"


# ---------------------------------------------------------------------------
# Escritura de checkpoint LATCKPT v1
# ---------------------------------------------------------------------------

DTYPES = {
    "F64": ("<d", 8),
    "F32": ("<f", 4),
    "I32": ("<i", 4),
    "I64": ("<q", 8),
}


def aplanar(valores):
    if isinstance(valores, (list, tuple)):
        out = []
        for v in valores:
            out.extend(aplanar(v))
        return out
    return [valores]


def escribir_ckpt(ruta: Path, config, pesos):
    """Escribe `pesos` (dict nombre -> (dtype, forma, valores)) en LATCKPT v1."""
    entradas = {}
    payload = bytearray()
    for nombre, (dtype, forma, valores) in pesos.items():
        fmt, esz = DTYPES[dtype]
        planos = aplanar(valores)
        esperado = math.prod(forma)
        assert len(planos) == esperado, (nombre, len(planos), esperado)
        inicio = len(payload)
        for v in planos:
            if dtype == "F32":
                # Cuantizar al mismo float32 que guarda el archivo.
                v = struct.unpack("<f", struct.pack("<f", v))[0]
            payload.extend(struct.pack(fmt, v))
        fin = len(payload)
        assert fin - inicio == esperado * esz
        entradas[nombre] = {
            "dtype": dtype,
            "shape": list(forma),
            "data_offsets": [inicio, fin],
        }
    cabecera = {
        "version": 1,
        "estado": {"config": config},
        "tensores": entradas,
    }
    jbytes = json.dumps(cabecera, ensure_ascii=True, separators=(",", ":")).encode("utf-8")
    # La cabecera binaria mide 24 bytes (multiplo de 8): el JSON se alinea a 8.
    if len(jbytes) % 8:
        jbytes += b" " * (8 - len(jbytes) % 8)
    ruta.parent.mkdir(parents=True, exist_ok=True)
    with open(ruta, "wb") as f:
        f.write(b"LATCKPT\x00")
        f.write(struct.pack("<IIQ", 1, 0, len(jbytes)))
        f.write(jbytes)
        f.write(payload)
    return ruta


# ---------------------------------------------------------------------------
# Algebra de referencia (listas de Python; dimensiones diminutas)
# ---------------------------------------------------------------------------

def matmul(a, b):
    n = len(a)
    d = len(a[0])
    m = len(b[0])
    assert len(b) == d
    out = [[0.0] * m for _ in range(n)]
    for i in range(n):
        for k in range(d):
            aik = a[i][k]
            if aik == 0.0:
                continue
            bk = b[k]
            for j in range(m):
                out[i][j] += aik * bk[j]
    return out


def sumar_filas(a, b):
    return [[x + y for x, y in zip(fa, fb)] for fa, fb in zip(a, b)]


def activar(x, nombre):
    if nombre == "relu":
        return [[v if v > 0.0 else 0.0 for v in fila] for fila in x]
    if nombre == "sigmoide":
        return [[1.0 / (1.0 + math.exp(-v)) for v in fila] for fila in x]
    if nombre == "tanh":
        return [[math.tanh(v) for v in fila] for fila in x]
    raise ValueError(nombre)


def normalizar(x, peso, sesgo, config):
    eps = config["eps"]
    d = config["dimension"]
    out = []
    for fila in x:
        if config["normalizacion"] == "rmsnorm":
            ms = sum(v * v for v in fila) / d
            inv = 1.0 / math.sqrt(ms + eps)
            out.append([fila[j] * inv * peso[j] for j in range(d)])
        else:
            media = sum(fila) / d
            var = sum((v - media) ** 2 for v in fila) / d
            inv = 1.0 / math.sqrt(var + eps)
            out.append([(fila[j] - media) * inv * peso[j] + sesgo[j] for j in range(d)])
    return out


def softmax(v):
    m = max(v)
    exps = [math.exp(x - m) for x in v]
    s = sum(exps)
    return [x / s for x in exps]


def atencion_causal(q, k, v, cabezas, claves_cache=None, valores_cache=None, pos=0):
    """Atiende q (L x D) contra las claves/valores cacheados [0, pos+L).

    Si no se pasa cache, `k`/`v` son la secuencia completa y cada consulta i
    atiende 0..i. Si se pasa, las filas nuevas ya deben estar en la cache en
    [pos, pos+L) (se copian aqui si se omite).
    """
    L = len(q)
    D = len(q[0])
    hd = D // cabezas
    if claves_cache is None:
        claves_cache = [fila[:] for fila in k]
        valores_cache = [fila[:] for fila in v]
    out = [[0.0] * D for _ in range(L)]
    escala = 1.0 / math.sqrt(hd)
    for i in range(L):
        n_claves = pos + i + 1
        for h in range(cabezas):
            base = h * hd
            puntajes = []
            for j in range(n_claves):
                dot = sum(q[i][base + d] * claves_cache[j][base + d] for d in range(hd))
                puntajes.append(dot * escala)
            probs = softmax(puntajes)
            for d in range(hd):
                out[i][base + d] = sum(probs[j] * valores_cache[j][base + d] for j in range(n_claves))
    return out


def forward(pesos, config, tokens, pos=0, caches=None):
    """Devuelve (logits [V], caches_actualizadas). `caches` es lista por capa."""
    V = config["vocabulario"]
    D = config["dimension"]
    H = config["cabezas"]
    Lmax = config["longitud_maxima"]
    L = len(tokens)
    assert 1 <= L and pos + L <= Lmax
    x = [[pesos["embedding.tokens"][t][d] + pesos["embedding.posicion"][pos + i][d]
          for d in range(D)] for i, t in enumerate(tokens)]
    if caches is None:
        caches = [{"k": [[0.0] * D for _ in range(Lmax)],
                   "v": [[0.0] * D for _ in range(Lmax)]}
                  for _ in range(config["capas"])]
    for capa in range(config["capas"]):
        pre = f"capas.{capa}."
        xn = normalizar(x, pesos[pre + "norm1.peso"], pesos[pre + "norm1.sesgo"], config)
        q = matmul(xn, pesos[pre + "atencion.q"])
        k = matmul(xn, pesos[pre + "atencion.k"])
        v = matmul(xn, pesos[pre + "atencion.v"])
        cache = caches[capa]
        for i in range(L):
            cache["k"][pos + i] = k[i][:]
            cache["v"][pos + i] = v[i][:]
        a = atencion_causal(q, k, v, H, cache["k"], cache["v"], pos)
        a = matmul(a, pesos[pre + "atencion.o"])
        x = sumar_filas(x, a)
        xn2 = normalizar(x, pesos[pre + "norm2.peso"], pesos[pre + "norm2.sesgo"], config)
        h = matmul(xn2, pesos[pre + "mlp.w1"])
        h = activar(h, config["activacion"])
        h = matmul(h, pesos[pre + "mlp.w2"])
        x = sumar_filas(x, h)
    xf = normalizar(x, pesos["final.norm.peso"], pesos["final.norm.sesgo"], config)
    logits = matmul([xf[-1]], pesos["cabeza.peso"])[0]
    assert len(logits) == V
    return logits, caches


def forward_con_cache_por_tramos(pesos, config, tramos):
    """Ejecuta `tramos` incrementalmente y devuelve los logits finales."""
    caches = None
    pos = 0
    logits = None
    for tramo in tramos:
        logits, caches = forward(pesos, config, tramo, pos=pos, caches=caches)
        pos += len(tramo)
    return logits


# ---------------------------------------------------------------------------
# Generacion de pesos determinista
# ---------------------------------------------------------------------------

def redondear_matriz(m, decimales=6):
    return [[round(v, decimales) for v in fila] for fila in m]


def redondear_vec(v, decimales=6):
    return [round(x, decimales) for x in v]


def gen_pesos(config, semilla):
    rng = random.Random(semilla)
    V = config["vocabulario"]
    D = config["dimension"]
    F = config["oculta"]
    Lmax = config["longitud_maxima"]
    dt = "F32" if config["tipo"] == "f32" else "F64"

    def mat(filas, columnas, escala):
        m = redondear_matriz([[rng.gauss(0.0, escala) for _ in range(columnas)]
                              for _ in range(filas)])
        # Cuantizar si el dtype es f32 para que la referencia use los mismos bits.
        if dt == "F32":
            m = [[struct.unpack("<f", struct.pack("<f", v))[0] for v in fila] for fila in m]
        return m

    def vec(n, base, escala):
        v = redondear_vec([base + rng.gauss(0.0, escala) for _ in range(n)])
        if dt == "F32":
            v = [struct.unpack("<f", struct.pack("<f", x))[0] for x in v]
        return v

    pesos = {}
    orden = []
    pesos["embedding.tokens"] = mat(V, D, 0.25)
    orden.append(("embedding.tokens", (V, D)))
    pesos["embedding.posicion"] = mat(Lmax, D, 0.25)
    orden.append(("embedding.posicion", (Lmax, D)))
    for i in range(config["capas"]):
        pre = f"capas.{i}."
        for nombre, datos, forma in [
            (pre + "norm1.peso", vec(D, 1.0, 0.1), (D,)),
            (pre + "norm1.sesgo", vec(D, 0.0, 0.1), (D,)),
            (pre + "atencion.q", mat(D, D, 1.0 / math.sqrt(D)), (D, D)),
            (pre + "atencion.k", mat(D, D, 1.0 / math.sqrt(D)), (D, D)),
            (pre + "atencion.v", mat(D, D, 1.0 / math.sqrt(D)), (D, D)),
            (pre + "atencion.o", mat(D, D, 1.0 / math.sqrt(D)), (D, D)),
            (pre + "norm2.peso", vec(D, 1.0, 0.1), (D,)),
            (pre + "norm2.sesgo", vec(D, 0.0, 0.1), (D,)),
            (pre + "mlp.w1", mat(D, F, 1.0 / math.sqrt(D)), (D, F)),
            (pre + "mlp.w2", mat(F, D, 1.0 / math.sqrt(F)), (F, D)),
        ]:
            pesos[nombre] = datos
            orden.append((nombre, forma))
    for nombre, datos, forma in [
        ("final.norm.peso", vec(D, 1.0, 0.1), (D,)),
        ("final.norm.sesgo", vec(D, 0.0, 0.1), (D,)),
        ("cabeza.peso", mat(D, V, 1.0 / math.sqrt(D)), (D, V)),
    ]:
        pesos[nombre] = datos
        orden.append((nombre, forma))
    # Verificar formas implicitamente al escribir.
    salida = {}
    for nombre, forma in orden:
        datos = pesos[nombre]
        salida[nombre] = (dt, forma, datos)
    return pesos, salida


def main():
    DATOS.mkdir(parents=True, exist_ok=True)
    modelos = []

    # Modelo A: LayerNorm, f64, 2 capas, activacion ReLU.
    config_a = {
        "vocabulario": 12,
        "dimension": 8,
        "cabezas": 2,
        "capas": 2,
        "oculta": 16,
        "longitud_maxima": 8,
        "eps": 1e-5,
        "activacion": "relu",
        "normalizacion": "layernorm",
        "tipo": "f64",
    }
    tokens_a = [1, 4, 2, 7, 0, 3]
    tramos_a = [[1, 4], [2, 7], [0], [3]]

    # Modelo B: RMSNorm, f32, 1 capa, activacion tanh.
    config_b = {
        "vocabulario": 8,
        "dimension": 4,
        "cabezas": 2,
        "capas": 1,
        "oculta": 8,
        "longitud_maxima": 6,
        "eps": 1e-5,
        "activacion": "tanh",
        "normalizacion": "rmsnorm",
        "tipo": "f32",
    }
    tokens_b = [5, 0, 7, 2]
    tramos_b = [[5], [0, 7], [2]]

    for archivo, config, semilla, tokens, tramos in [
        ("ia_transformer.ckpt", config_a, 20260924, tokens_a, tramos_a),
        ("ia_transformer_rmsnorm.ckpt", config_b, 20260925, tokens_b, tramos_b),
    ]:
        pesos, salida = gen_pesos(config, semilla)
        escribir_ckpt(DATOS / archivo, config, salida)
        logits, _ = forward(pesos, config, tokens)
        # La cache por tramos debe coincidir con recalcular la secuencia entera.
        logits_cache = forward_con_cache_por_tramos(pesos, config, tramos)
        assert sum(len(t) for t in tramos) == len(tokens)
        assert [x for t in tramos for x in t] == tokens
        dif = max(abs(a - b) for a, b in zip(logits, logits_cache))
        assert dif < 1e-12, dif
        greedy = max(range(len(logits)), key=lambda i: logits[i])
        modelos.append({
            "archivo": archivo,
            "tokens": tokens,
            "greedy": greedy,
            "logits": logits,
            "diff_cache": dif,
        })

    ref = DATOS / "ia_transformer_ref.txt"
    with open(ref, "w", encoding="ascii", newline="\n") as f:
        f.write("# Referencia offline IA8 (tools/referencia_transformer.py)\n")
        f.write("# formato: bloque 'modelo <archivo>' ... 'fin'\n")
        for m in modelos:
            f.write(f"modelo {m['archivo']}\n")
            f.write("tokens " + " ".join(str(t) for t in m["tokens"]) + "\n")
            f.write(f"greedy {m['greedy']}\n")
            f.write("logits " + " ".join(repr(x) for x in m["logits"]) + "\n")
            f.write("fin\n")
    for m in modelos:
        print(f"{m['archivo']}: tokens={m['tokens']} greedy={m['greedy']} "
              f"diff_cache={m['diff_cache']:.3e}")
        print("  logits=" + " ".join(f"{x:.10f}" for x in m["logits"]))
    print(f"escrito {ref}")


if __name__ == "__main__":
    main()
