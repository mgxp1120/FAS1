from pathlib import Path
import numpy as np
from pbread import load

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / 'src' / 'ai_weights.h'
MODEL = Path(__file__).resolve().parent / 'm.pb'

W = {k: a.reshape(s) for k, (a, s) in load(str(MODEL)).items() if s}
EXPECTED = {
    'f1': (5, 5, 1, 32),
    'b1': (32,),
    'alpha1': (32,),
    'f2': (1, 1, 32, 40),
    'b2': (40,),
    'alpha2': (40,),
    'f3': (3, 3, 40, 5),
    'b3': (5,),
    'alpha3': (5,),
    'f4': (1, 1, 5, 32),
    'b4': (32,),
    'alpha4': (32,),
    'f5': (1, 1, 32, 4),
    'b5': (4,),
}

for name, shape in EXPECTED.items():
    if name not in W:
        raise KeyError(f'missing tensor: {name}')
    if tuple(W[name].shape) != shape:
        raise ValueError(f'unexpected shape for {name}: {W[name].shape} != {shape}')

d = []
off = []


def add(v):
    off.append(len(d) // 4)
    d.extend(np.asarray(v, np.float32).ravel())


def pad(v, n):
    arr = np.asarray(v, np.float32).ravel()
    if arr.size > n:
        raise ValueError(f'padding target too small: {arr.size} > {n}')
    return np.pad(arr, (0, n - arr.size))


f = W['f1']
add([f[y, x, 0, o] for y in range(5) for x in range(5) for o in range(32)])
add(W['b1'])
add(W['alpha1'])
add([W['f2'][0, 0, i * 4:i * 4 + 4, o] for o in range(5) for i in range(8)])
add(pad(W['b2'], 8))
add(pad(W['alpha2'], 8))
add([pad(W['f3'][y, x, :, o], 8) for y in range(3) for x in range(3) for o in range(5)])
add(pad(W['b3'], 8))
add(pad(W['alpha3'], 8))
add([W['f4'][0, 0, c, g * 4:g * 4 + 4] for g in range(8) for c in range(5)])
add(W['b4'])
add(W['alpha4'])
add([W['f5'][0, 0, i * 4:i * 4 + 4, o] for o in range(4) for i in range(8)])
add(pad(W['b5'], 4))

content = '#pragma once\n// Gerado por tools/gen.py (FSRCNN-small x2, Apache 2.0)\nstatic const float kWeights[] = {'
content += ','.join('%.8ef' % v for v in d)
content += '};\n'
content += ''.join('#define AI_O%d "%d"\n' % (i, o) for i, o in enumerate(off))
SRC.write_text(content, encoding='utf-8')
print(f'wrote {SRC}')
