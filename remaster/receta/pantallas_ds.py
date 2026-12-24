"""pantallas_ds.py <files de la ROM> <salida>: lo que el juego dibuja en 2D, compuesto como en la DS.

celdas.pkl  iconos, botones y letras: cada celda con sus piezas y la huella que calcula el motor
bg.pkl      fondos enteros: mapas y pantallas [(nombre, colores RGB555 o -1 transparente)]"""
import os, sys, pickle
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(1, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from multiprocessing import Pool
import numpy as np
from hilos import cuantos
from extraer import lz, u16, u32, fnv
OW=[[8,16,32,64],[16,32,32,64],[8,8,16,32]]; OH=[[8,16,32,64],[8,8,16,32],[16,32,32,64]]
def walk(b,n,out):
    if len(b)<12: return
    if b[:4]==b'NARC':
        p=16; nf=u32(b,p+8); fat=p+12; q=p+u32(b,p+4); q+=u32(b,q+4); img=q+8; L=[]
        for k in range(nf): walk(b[img+u32(b,fat+k*8):img+u32(b,fat+k*8+4)],f'{n}/{k}',L)
        hojas=[x for x in L if isinstance(x,tuple)]
        if hojas: out.append([n,hojas])
        out+= [x for x in L if isinstance(x,list)]
    elif b[:4] in(b'RGCN',b'RLCN',b'RECN',b'RCSN'): out.append((b[:4].decode(),int(n.rsplit('/',1)[1]) if '/' in n else 0,b))
    elif b[0] in(0x10,0x11):
        d=lz(b)
        if d: walk(d,n,out)
def ncgr(b):
    c=0x10; h,w=u16(b,c+8),u16(b,c+10); bpp={3:4,4:8}.get(u32(b,c+12)); lin=u32(b,c+20)&0xFF; sz=u32(b,c+24); o=c+8+u32(b,c+28)
    if not bpp: return None
    d=np.frombuffer(b[o:o+sz],np.uint8)
    if bpp==4: d=np.stack([d&15,d>>4],1).ravel()
    n=len(d)//64; d=d[:n*64]
    if lin and w not in(0,0xFFFF) and n%w==0: d=d.reshape(n//w*8,w*8).reshape(n//w,8,w,8).swapaxes(1,2).reshape(n,8,8)
    return bpp,d.reshape(n,8,8)
def nclr(b):
    c=0x10; sz=u32(b,c+16); o=c+8+u32(b,c+20); d=np.frombuffer(b[o:o+sz],'<u2')&0x7FFF
    r=np.zeros(4096,np.uint16); r[:min(len(d),4096)]=d[:4096]; return r
def ncer(b):
    c=0x10; n,at=u16(b,c+8),u16(b,c+10); a=c+8+u32(b,c+12); mp=u32(b,c+16)&0xFF; st=16 if at&1 else 8; R=[]
    for k in range(n):
        e=a+k*st; m=u16(b,e); o=a+n*st+u32(b,e+4); L=[]
        for j in range(m):
            q=o+j*6
            if q+6>len(b): break
            L.append((u16(b,q),u16(b,q+2),u16(b,q+4)))
        R.append(L)
    return mp,R
def huella(px):   # px: h x w, color RGB555 o -1 transparente (sin voltear)
    v=np.where(px<0,0x8000,px).astype('<u2'); return fnv((0xCBF29CE484222325^px.shape[1]<<32^px.shape[0]<<40),v.tobytes())
def celda(L,mp,cg,pl):
    bpp,T=cg; P=[]
    for a0,a1,a2 in L:
        sh,sz=a0>>14&3,a1>>14&3
        if sh==3 or (a0>>10&3)>1: continue
        w,h=OW[sh][sz],OH[sh][sz]; c8=a0>>13&1
        if (bpp==8)!=bool(c8): c8=bpp==8
        t=(a2&0x3FF)<<(mp if mp<4 else 0); t=t//2 if bpp==8 else t; nt=w*h//64
        if t+nt>len(T) or mp>=4: return None
        g=T[t:t+nt].reshape(h//8,w//8,8,8).swapaxes(1,2).reshape(h,w).astype(int)
        px=np.where(g>0,pl[(g if bpp==8 else g+(a2>>12)*16)&4095].astype(int),-1)
        x=a1&0x1FF; x-=512*(x>=256); y=a0&0xFF; y-=256*(y>=128); af=a0&0x100; hf,vf=(0,0) if af else (a1>>12&1,a1>>13&1)
        if af and a0&0x200: x+=w//2; y+=h//2
        P.append((x,y,w,h,hf,vf,px))
    return P
def job(f):
    out=[]; walk(open(f,'rb').read(),f.split('/files/')[1],out); R=[]
    for n,L in [x for x in out if isinstance(x,list)]:
        G=[(i,ncgr(b)) for m,i,b in L if m=='RGCN']; G=[g for g in G if g[1]]; C=[(i,nclr(b)) for m,i,b in L if m=='RLCN']
        for m,i,b in L:
            if m!='RECN': continue
            try: mp,cells=ncer(b)
            except Exception: continue
            need=max([((a2&0x3FF)<<mp)+1 for c in cells for _,_,a2 in c] or [0])
            gs=sorted([g for g in G if len(g[1][1])*(2 if g[1][0]==8 else 1)>=need],key=lambda g:abs(g[0]-i))[:2]; cs=sorted(C,key=lambda g:abs(g[0]-i))[:3]
            for gi,g in gs:
                for ci,p in cs:
                    for k,c in enumerate(cells):
                        q=celda(c,mp,g,p)
                        if q: R.append((f'{n}:{i}:{gi}:{ci}:{k}',q))
    return R
def anda(b,n,f):
    if len(b)<12: return
    if b[:4]==b'NARC':
        p=16; nf=u32(b,p+8); fat=p+12; q=p+u32(b,p+4); q+=u32(b,q+4); img=q+8
        for k in range(nf): anda(b[img+u32(b,fat+k*8):img+u32(b,fat+k*8+4)],f'{n}/{k}',f)
    elif b[0] in(0x10,0x11) and b[:4] not in(b'RGCN',):
        d=lz(b); d and anda(bytes(d),n,f)
    else: f(b[:4],n,b)
def fondos(R,sal):
    V=[]; H={}
    def mete(n,px):
        if (px<0).all(): return
        k=(px.shape,px.tobytes())
        if k not in H: H[k]=n; V.append((n,px))
    def pinta(T,bpp,pl,ent,w,h,n):    # ent: entradas del mapa, h x w baldosas, ya ordenadas
        t=ent&0x3FF; ok=t<len(T); g=T[np.where(ok,t,0)].astype(int)
        g=np.where((ent>>10&1)[...,None,None]>0,g[...,::-1],g); g=np.where((ent>>11&1)[...,None,None]>0,g[:,:,::-1],g)
        p=(ent>>12)[...,None,None]; idx=p*(256 if bpp==8 else 16)+g
        px=np.where((g>0)&ok[...,None,None],pl[idx&4095].astype(int),-1); return px.swapaxes(1,2).reshape(h*8,w*8).astype(np.int16)
    for r,_,F in os.walk(R+'Map2D'):
        for x in sorted(F):
            L=[]; n=(r+'/'+x)[len(R):].replace('\\','/'); anda(open(r+'/'+x,'rb').read(),n,lambda m,k,b:L.append(b))
            if len(L)!=3: print('raro',n,[len(b) for b in L]) if n.count('/')<2 else None; continue
            T=np.frombuffer(L[0][:len(L[0])//64*64],np.uint8).reshape(-1,8,8); pl=np.zeros(4096,np.uint16); q=np.frombuffer(L[1],'<u2')&0x7FFF; pl[:len(q)]=q
            mete(n,pinta(T,8,pl,np.frombuffer(L[2],'<u2').reshape(24,32).astype(int),32,24,n))
    
    for d in ('Screen','English','Spanish','French','German','Italian'):
        for r,_,F in os.walk(R+d):
            for x in sorted(F):
                n=(r+'/'+x)[len(R):].replace('\\','/'); L=[]
                if 'Message' in n or x.endswith('.srl'): continue
                anda(open(r+'/'+x,'rb').read(),n,lambda m,k,b:L.append((m,k,b)))
                G=[(i,ncgr(b)) for i,(m,k,b) in enumerate(L) if m==b'RGCN']; G=[g for g in G if g[1]]; C=[(i,nclr(b)) for i,(m,k,b) in enumerate(L) if m==b'RLCN']
                for i,(m,k,b) in enumerate(L):
                    if m!=b'RCSN': continue
                    w,h=u16(b,0x18)//8,u16(b,0x1a)//8; sz=u32(b,0x20); fmt=u32(b,0x1c)&0xFFFF; raw=b[0x24:0x24+sz]
                    if len(raw)!=w*h*2: print('tam',n,w,h,len(raw)); continue
                    e=np.frombuffer(raw,'<u2').astype(int); B=[]
                    if w>32 or h>32: e=np.concatenate([np.concatenate([e[(by*(w//32)+bx)*1024:(by*(w//32)+bx)*1024+1024].reshape(32,32) for bx in range(w//32)],1) for by in range(h//32)],0)
                    else: e=e.reshape(h,w)
                    for gi,g in sorted([g for g in G if len(g[1][1])>(e&0x3FF).max()] or G,key=lambda g:abs(g[0]-i))[:2]:
                        for ci,p in sorted(C,key=lambda g:abs(g[0]-i))[:3]: mete(f'{k}:{gi}:{ci}',pinta(g[1],g[0],p,e,w,h,n))
    # el relieve de la pantalla de inicio: cinco tramos que usan la paleta de la portada
    pl=[]; anda(open(R+'Screen/Bg/Cover.bin','rb').read(),'C',lambda m,k,b:pl.append(nclr(b)) if k=='C/3' else None)
    for x in 'abcde':
        L=[]; anda(open(R+f'Screen/Bg/Tape_{x}.bin','rb').read(),'T',lambda m,k,b:L.append(b)); g=ncgr(L[0]); e=np.frombuffer(L[1][0x24:0x24+4096],'<u2').astype(int)
        mete(f'Screen/Bg/Tape_{x}.bin',pinta(g[1],g[0],pl[0],np.concatenate([e[:1024].reshape(32,32),e[1024:].reshape(32,32)],1),64,32,x))
    pickle.dump(V,open(sal+'/bg.pkl','wb')); print(len(V),'fondos')
def celdas_(src,sal):
    fs=[os.path.join(a,f).replace('\\','/') for a,_,ff in os.walk(src) for f in ff if f.endswith('.bin') and ('/Screen/' in a.replace('\\','/')+'/' or '/Map2D' in a.replace('\\','/'))]
    orden={n:i for i,n in enumerate(open(os.path.join(os.path.dirname(os.path.abspath(__file__)),'datos/pantallas.txt')).read().split('\n'))}; fs.sort(key=lambda f:(orden.get(f.split('/files/')[1],1<<30),f))   # de las celdas repetidas vale la primera
    H={}; celdas={}; tot=0
    with Pool(cuantos(8, 1)) as pool:
        for R in pool.imap(job,fs,2):
            for n,P in R:
                tot+=1; hs=[huella(p[6]) for p in P]; k=tuple((p[0]-P[0][0],p[1]-P[0][1],h) for p,h in zip(P,hs))
                nuevas=[h for h,p in zip(hs,P) if h not in H and (p[6]>=0).any()]
                for h,p in zip(hs,P): H.setdefault(h,p[6].shape)
                if nuevas and k not in celdas: celdas[k]=(n,[(*p,h) for p,h in zip(P,hs)])
    pickle.dump(list(celdas.values()),open(sal+'/celdas.pkl','wb'))
    print(len(fs),'archivos',tot,'celdas leidas;',len(celdas),'distintas;',len(H),'piezas;',sum(a*b for a,b in H.values())//1024,'K pixeles DS')
if __name__=='__main__':
    src,sal=sys.argv[1].replace('\\','/').rstrip('/'),sys.argv[2]; os.makedirs(sal,exist_ok=True); fondos(src+'/',sal); celdas_(src,sal)
