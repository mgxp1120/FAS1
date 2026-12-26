import numpy as np
def fields(b):
    i=0
    def vi():
        nonlocal i
        r=s=0
        while True:
            c=b[i];i+=1;r|=(c&127)<<s;s+=7
            if c<128: return r
    while i<len(b):
        k=vi();f,w=k>>3,k&7
        if w==0: v=vi()
        elif w==2: n=vi();v=b[i:i+n];i+=n
        elif w==5: v=b[i:i+4];i+=4
        else: v=b[i:i+8];i+=8
        yield f,v
def load(p):
    out={}
    for f,node in fields(open(p,'rb').read()):
        if f!=1: continue
        d=dict((a,b) for a,b in fields(node) if a in(1,2))
        for a,v in fields(node):
            if a!=5: continue
            kv=dict(fields(v))
            if kv[1]!=b'value': continue
            t=dict(fields(dict(fields(kv[2]))[8])) if 8 in dict(fields(kv[2])) else None
            if t and t.get(1)==1:
                shape=[dict(fields(x)).get(1,0) for k,x in fields(t.get(2,b'')) if k==2]
                raw=t.get(4) or t.get(5)
                out[d[1].decode()]=(np.frombuffer(raw,'<f4'),shape)
    return out
