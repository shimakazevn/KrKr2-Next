"""Writes a small PSB from Python values: version 3 and plain, or 1, 2 and 4, and with the cipher of the plugin (flags 1: header, 2: body)."""
import struct, zlib
class Res(bytes): pass
class Flag: # true or false of its own type, as only some writers use it
    def __init__(self,on): self.on=on
class F32(float): """a number of 4 bytes; 0 takes one byte"""
def arr(v):
    v=list(v); n=max(1,(len(v).bit_length()+7)//8); m=max(v) if v else 0; w=max(1,(m.bit_length()+7)//8)
    return bytes([0x0C+n])+len(v).to_bytes(n,'little')+bytes([0x0C+w])+b''.join(x.to_bytes(w,'little') for x in v)
class Extra(bytes): """a resource of the second list, version 4"""
class Cipher:
    def __init__(self,seed=391022973): self.s=[123456789,362436069,521288629,seed]; self.w=0
    def run(self,b):
        o=bytearray()
        for x in b:
            if not self.w:
                a,q,r,w=self.s; t=(a<<11&0xffffffff)^a; n=((w>>11^t)>>8)^w^t; self.s=[q,r,w,n]; self.w=n
            o.append(x^self.w&255); self.w>>=8
        return bytes(o)
def build(root,version=3,flags=0):
    names=set(); strs={}; res=[]; extra=[]
    def scan(o):
        if isinstance(o,dict):
            for k,x in o.items(): names.add(k.encode()); scan(x)
        elif isinstance(o,list):
            for x in o: scan(x)
        elif isinstance(o,str): strs.setdefault(o,len(strs))
    scan(root); names=sorted(names); idx={n.decode():i for i,n in enumerate(names)}
    kids={(): {}}
    for n in names:
        for i in range(len(n)): kids.setdefault(n[:i],{}) if i else None
    tree={b'':set()}
    for n in names:
        z=n+b'\0'
        for i in range(len(z)): tree.setdefault(z[:i],set()).add(z[i])
    used={0}; nxt={}; par={0:0}; pos={b'':0}; ends=[0]*len(names)
    for p in sorted(tree,key=len):
        cs=sorted(tree[p]); b=1
        while any(b+c in used for c in cs): b+=1
        nxt[pos[p]]=b
        for c in cs:
            t=b+c; used.add(t); par[t]=pos[p]
            if c==0: i=names.index(p); ends[i]=t; nxt[t]=i
            else: pos[p+bytes([c])]=t
    N=max(used)+1
    blob_names=arr([nxt.get(i,0) for i in range(N)])+arr([par.get(i,0) for i in range(N)])+arr(ends)
    def val(o):
        if o is None: return b'\x01'
        if isinstance(o,Flag): return b'\x03' if o.on else b'\x02'
        if isinstance(o,Extra): extra.append(bytes(o)); i=len(extra)-1; n=max(1,(i.bit_length()+7)//8); return bytes([0x21+n])+i.to_bytes(n,'little')
        if isinstance(o,Res): res.append(bytes(o)); return b'\x19'+bytes([len(res)-1])
        if isinstance(o,bool): o=int(o)
        if isinstance(o,int):
            if o==0: return b'\x04'
            n=1
            while not -(1<<(8*n-1))<=o<(1<<(8*n-1)): n+=1
            return bytes([4+n])+o.to_bytes(n,'little',signed=True)
        if isinstance(o,F32): return b'\x1e'+struct.pack('<f',o) if o else b'\x1d'
        if isinstance(o,float): return b'\x1f'+struct.pack('<d',o)
        if isinstance(o,str): return b'\x16'+strs[o].to_bytes(2,'little')
        if isinstance(o,list): it=[val(x) for x in o]; head=b'\x20'
        else:
            ks=sorted(o,key=lambda k:idx[k]); it=[(b'\x12'+idx[k].to_bytes(2,'little') if version==1 else b'')+val(o[k]) for k in ks]; head=b'\x21'+(b'' if version==1 else arr(idx[k] for k in ks))
        off=[]; p=0
        for x in it: off.append(p); p+=len(x)
        return head+arr(off)+b''.join(it)
    body=val(root); sd=b''; so=[]
    for t in strs: so.append(len(sd)); sd+=t.encode()+b'\0'
    H=0x28 if version<3 else 0x38 if version>3 else 0x2C; out=b''; at=lambda: H+len(out)
    if version==1:
        q=0; ks=[]
        for n in names: ks.append(q); q+=len(n)+1
        out+=arr(ks); blob_names=b''.join(n+b'\0' for n in names)
    o_names=at(); out+=blob_names; o_ent=at(); out+=body; o_str=at(); out+=arr(so); o_sd=at(); out+=sd
    more=b''
    if version>3:
        q=0; eo=[]
        for r in extra: eo.append(q); q+=len(r)
        more=struct.pack('<I',at()); out+=arr(eo); more+=struct.pack('<I',at()); out+=arr(len(r) for r in extra); more+=struct.pack('<I',at()); out+=b''.join(extra)
    o_co=at(); q=0; co=[]
    for r in res: co.append(q); q+=len(r)
    out+=arr(co); o_cl=at(); out+=arr(len(r) for r in res); 
    while at()%16: out+=b'\0'
    o_cd=at(); out+=b''.join(res)
    w=struct.pack('<8I',H,o_names,o_str,o_sd,o_co,o_cl,o_cd,o_ent)
    c=Cipher(); end=struct.unpack('<I',more[:4])[0] if version>3 else o_co
    if version<3: return b'PSB\0'+struct.pack('<HH',version,0)+w+c.run(out[:end-H])+out[end-H:] # its body is always sealed
    a=zlib.adler32(w); a=zlib.adler32(more,a) if version>3 else a; w+=struct.pack('<I',a&0xffffffff)
    if flags&1: w=c.run(w); more=c.run(more)
    if flags&2: out=c.run(out[:end-H])+out[end-H:]
    return b'PSB\0'+struct.pack('<HH',version,flags)+w+more+out
