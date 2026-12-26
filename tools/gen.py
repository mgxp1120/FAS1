import numpy as np
from pbread import load
W={k:a.reshape(s) for k,(a,s) in load('tools/m.pb').items() if s}
d=[];off=[]
def add(v): off.append(len(d)//4); d.extend(np.asarray(v,np.float32).ravel())
def pad(v,n): return np.pad(v,(0,n-len(v)))
f=W['f1']; add([f[y,x,0,o] for y in range(5) for x in range(5) for o in range(32)])
add(W['b1']); add(W['alpha1'])
add([W['f2'][0,0,i*4:i*4+4,o] for o in range(5) for i in range(8)])
add(pad(W['b2'],8)); add(pad(W['alpha2'],8))
add([pad(W['f3'][y,x,:,o],8) for y in range(3) for x in range(3) for o in range(5)])
add(pad(W['b3'],8)); add(pad(W['alpha3'],8))
add([W['f4'][0,0,c,g*4:g*4+4] for g in range(8) for c in range(5)])
add(W['b4']); add(W['alpha4'])
add([W['f5'][0,0,i*4:i*4+4,o] for o in range(4) for i in range(8)])
add(pad(W['b5'],4))
open('src/ai_weights.h','w').write('#pragma once\n// Gerado por tools/gen.py (FSRCNN-small x2, Apache 2.0)\nstatic const float kWeights[] = {'+','.join('%.8ef'%v for v in d)+'};\n'
 +''.join('#define AI_O%d "%d"\n'%(i,o) for i,o in enumerate(off)))
