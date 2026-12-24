# extraer.py <carpeta files> <salida>: todas las texturas 3D del juego, con la misma huella que calcula el motor
import os,sys,struct,json
from multiprocessing import Pool
from collections import defaultdict
import numpy as np
sys.path.insert(1,os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from hilos import cuantos
from PIL import Image
u16=lambda b,o:struct.unpack_from('<H',b,o)[0]; u32=lambda b,o:struct.unpack_from('<I',b,o)[0]
M=(1<<64)-1; PR=0x100000001B3
def lz(b):
    t=b[0]; n=u32(b,0)>>8; p=4
    if n==0 or n>1<<25: return None
    o=bytearray()
    try:
        while len(o)<n:
            f=b[p]; p+=1
            for k in range(8):
                if len(o)>=n: break
                if not f&(0x80>>k): o.append(b[p]); p+=1; continue
                a=b[p]
                if t==0x10: L=(a>>4)+3; d=((a&15)<<8|b[p+1])+1; p+=2
                else:
                    i=a>>4
                    if i==0: L=((a&15)<<4|b[p+1]>>4)+0x11; d=((b[p+1]&15)<<8|b[p+2])+1; p+=3
                    elif i==1: L=((a&15)<<12|b[p+1]<<4|b[p+2]>>4)+0x111; d=((b[p+2]&15)<<8|b[p+3])+1; p+=4
                    else: L=i+1; d=((a&15)<<8|b[p+1])+1; p+=2
                if d>len(o): return None
                for _ in range(L): o.append(o[-d])
    except IndexError: return None
    return bytes(o)
def walk(b,name,out):
    if len(b)<16: return
    if b[:4]==b'NARC':
        p=16; nf=u32(b,p+8); fat=p+12; q=p+u32(b,p+4); fnt=q; q+=u32(b,q+4); img=q+8
        names={}
        try:
            base=fnt+8; nd=u16(b,base+6)
            for d in range(nd):
                s=base+u32(b,base+d*8); i=u16(b,base+d*8+4)
                while b[s]:
                    L=b[s]&127; nm=b[s+1:s+1+L].decode('latin1')
                    if b[s]&128: s+=L+3
                    else: names[i]=nm; i+=1; s+=L+1
        except Exception: pass
        for k in range(nf): walk(b[img+u32(b,fat+k*8):img+u32(b,fat+k*8+4)],name+'/'+names.get(k,str(k)),out)
    elif b[:4] in(b'BMD0',b'BTX0'):
        for k in range(u16(b,14)):
            o=u32(b,16+k*4); out.append((name,b[o:o+4],b[o:o+u32(b,o+4)]))
    elif b[0] in(0x10,0x11):
        d=lz(b)
        if d: walk(d,name,out)
def dic(b,o):
    n=b[o+1]; e=o+u16(b,o+6); sz=u16(b,e); nm=e+u16(b,e+2)
    return [(b[nm+k*16:nm+k*16+16].split(b'\0')[0].decode('latin1'),e+4+k*sz) for k in range(n)]
def pares(b):
    r=set()
    for _,e in dic(b,8):
        m=u32(b,e); mt=m+u32(b,m+8); T={};P={}
        for D,o in((T,u16(b,mt)),(P,u16(b,mt+2))):
            for nm,x in dic(b,mt+o):
                for j in range(b[x+2]): D[b[mt+u16(b,x)+j]]=nm
        r|={(T[i],P[i]) for i in T if i in P}
    return r
def job(f):
    b=open(f,'rb').read(); out=[]; nm=f.split('/files/')[1]
    try: walk(b,nm,out)
    except Exception as e: return nm,[],set(),repr(e)
    pr=set()
    for _,t,x in out:
        if t==b'MDL0':
            try: pr|=pares(x)
            except Exception: pass
    return nm,[(n,x) for n,t,x in out if t==b'TEX0'],pr,None
def fnv(h,b):
    for c in b: h=((h^c)*PR)&M
    return h
def texs(a):
    name,b,pr=a; res=[]
    td=u32(b,0x14); cd=u32(b,0x24); ci=u32(b,0x28); pd=u32(b,0x38); T=dic(b,u16(b,0x0E)); P={}
    for n,e in dic(b,u32(b,0x34)): P[n]=pd+(u16(b,e)<<3)
    for n,e in T:
        tp=u32(b,e); f=tp>>26&7
        if f==0: continue
        w=8<<(tp>>20&7); h=8<<(tp>>23&7); c0=tp>>29&1
        if f<2 or f>4: c0=0
        off=(tp&0xFFFF)<<3; L=w*h*[0,8,2,4,8,2,8,16][f]//8; s=(cd if f==5 else td)+off; tx=b[s:s+L]
        if len(tx)<L: continue
        base=fnv(0xCBF29CE484222325^f<<32^w<<40^h<<48^c0<<56&M,tx)
        c=[p for t,p in pr if t==n and p in P] or [p for p in P if p in(n,n+'_pl',n[:13]+'_pl')] or ([None] if f==7 else list(P)[:8])
        A=np.frombuffer(tx,np.uint8)
        if f==5: pi=np.frombuffer(b[ci+off//2:ci+off//2+w*h//8],'<u2')
        for p in dict.fromkeys(c):
            hh=base; col=lambda i:u16(b,P[p]+i*2)&0x7FFF if P[p]+i*2+2<=len(b) else 0
            al=np.full(w*h,31)
            if f==7: px=np.frombuffer(tx,'<u2'); al=np.where(px>>15,31,0); rgb=px&0x7FFF
            elif f==5:
                G=np.zeros((h,w),int); AL=np.full((h,w),31)
                for k,v in enumerate(pi.tolist()):
                    m=v>>14; a=(v&0x3FFF)*2; hh=((hh^m)*PR)&M; q=[col(a+j) for j in range([3,2,4,2][m])]
                    for x in q: hh=((hh^x)*PR)&M
                    R=lambda x:(x&31,x>>5&31,x>>10&31); J=lambda y:y[0]|y[1]<<5|y[2]<<10
                    if m==0: t=False
                    if m==1: q=q+[J([(i+j)>>1 for i,j in zip(R(q[0]),R(q[1]))]),0]
                    elif m==0: q=q+[0]
                    elif m==3: q=q+[J([(i*5+j*3)>>3 for i,j in zip(R(q[0]),R(q[1]))]),J([(i*3+j*5)>>3 for i,j in zip(R(q[0]),R(q[1]))])]
                    y,x=k//(w//4)*4,k%(w//4)*4; bits=tx[k*4:k*4+4]
                    for yy in range(4):
                        for xx in range(4):
                            i=bits[yy]>>(xx*2)&3; G[y+yy,x+xx]=q[i]
                            if m<2 and i==3: AL[y+yy,x+xx]=0
                rgb=G.ravel(); al=AL.ravel()
            else:
                if f==2: ix=np.stack([A>>s&3 for s in(0,2,4,6)],1).ravel()
                elif f==3: ix=np.stack([A&15,A>>4],1).ravel()
                elif f==1: ix=A&31; al=(A>>5).astype(int); al=(al<<2)+(al>>1)
                elif f==6: ix=A&7; al=(A>>3).astype(int)
                else: ix=A
                us=[i for i in np.unique(ix).tolist() if i or not c0]
                for i in us: hh=((hh^col(i))*PR)&M
                lut=np.array([col(i) for i in range(256)]); rgb=lut[ix]
                if c0: al=np.where(ix==0,0,31)
            im=np.stack([rgb&31,rgb>>5&31,rgb>>10&31],1).astype(int); im=im<<3|im>>2
            im=np.concatenate([im,(al*255//31)[:,None]],1).astype(np.uint8).reshape(h,w,4)
            res.append((f'{hh:016x}',name,n,p,f,im))
    return res
if __name__=='__main__':
    src,out=sys.argv[1].replace('\\','/'),sys.argv[2]; os.makedirs(out+'/orig',exist_ok=True)
    fs=[os.path.join(d,f).replace('\\','/') for d,_,ff in os.walk(src) for f in ff if f.endswith(('.bin','.nsbtx','.nsbmd','.narc'))]
    idx=defaultdict(list)
    with Pool(cuantos(8,.6)) as pool:
        R=pool.map(job,fs,8); bad=[r for r in R if r[3]]; gl=set().union(*[r[2] for r in R])
        W=[(n,x,r[2] or gl) for r in R for n,x in r[1]]; print(len(fs),'archivos',len(W),'TEX0',len(gl),'pares; fallos',len(bad),bad[:3] and [b[0::3] for b in bad[:3]],flush=True)
        for r in pool.imap_unordered(texs,W,4):
            for h,name,n,p,f,im in r:
                if h not in idx: Image.fromarray(im).save(f'{out}/orig/{h}.png')
                idx[h].append([name,n,p,f])
    json.dump(idx,open(out+'/indice.json','w')); print(len(idx),'texturas distintas')
