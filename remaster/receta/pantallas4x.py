"""pantallas4x.py prep|post ui|bg <carpeta>: iconos (ui2d.pak) y fondos (bg2d.pak) a 4x.

prep reune las imagenes en hojas (in/); se agrandan con los dos modelos y post las recorta, corrige y empaqueta."""
import os, sys, io, pickle, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(1, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from multiprocessing import Pool
import numpy as np
from PIL import Image, ImageFilter
from hilos import cuantos
PAD=16; modo,que,U=sys.argv[1:4] if len(sys.argv)>3 else os.environ['ST_PANTALLAS'].split('|'); U=U.rstrip('/')+'/'; os.environ['ST_PANTALLAS']='|'.join((modo,que,U))
def sangrar(a):
    rgb=a[...,:3].astype(float); m=(a[...,3]>0).astype(float)
    if m.all() or not m.any(): return rgb
    c=rgb*m[...,None]; w=m.copy(); out=rgb.copy(); done=m>0
    while not done.all():
        cc=c.copy(); ww=w.copy()
        for ax in(0,1):
            for s in(1,-1):
                r=np.roll(c,s,ax); q=np.roll(w,s,ax); cc+=r; ww+=q
        n=(~done)&(ww>0); out[n]=cc[n]/ww[n][:,None]; done|=n; c=out*done[...,None]; w=done.astype(float)
    return out
def pad(x,my,mx,p):
    o=lambda ax:(p,p) if ax else (0,0)
    x=np.pad(x,[(p,p),(0,0)]+[(0,0)]*(x.ndim-2),mode=my); return np.pad(x,[(0,0),(p,p)]+[(0,0)]*(x.ndim-2),mode=mx)
def rs(x,w,h,k): return np.stack([np.array(Image.fromarray(x[...,c].astype(np.float32),'F').resize((w,h),k)) for c in range(x.shape[2])],2)
def ampliar(a,x,mg=10,m=None):
    P=PAD; lo=pad(sangrar(a),'edge','edge',P); hh,ww=lo.shape[:2]
    g=lambda z:rs(rs(z,ww//2,hh//2,Image.BOX),ww*4,hh*4,Image.BICUBIC)
    for _ in range(2): x=x+g(lo)-g(x)
    v=np.pad(lo,((1,1),(1,1),(0,0)),mode='edge'); N=np.stack([v[1+i:1+i+hh,1+j:1+j+ww] for i in(-1,0,1) for j in(-1,0,1)])
    x=np.clip(np.clip(x,rs(N.min(0),ww*4,hh*4,Image.BILINEAR)-mg,rs(N.max(0),ww*4,hh*4,Image.BILINEAR)+mg),0,255)
    al=pad(a[...,3:].astype(float),'edge','edge',P)
    B=np.array(Image.fromarray(np.clip(rs(al,ww*4,hh*4,Image.BICUBIC)[...,0],0,255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(1.6))).astype(float)
    if m is not None and (a[...,3]<255).any():      # la silueta, redibujada por el mismo ampliador (m: la mascara ampliada)
        m=m[...,None].astype(float); alr=al
        for _ in range(2): m=m+g(alr)-g(m)
        v=np.pad(al[...,0],1,mode='edge'); N=np.stack([v[1+i:1+i+hh,1+j:1+j+ww] for i in(-1,0,1) for j in(-1,0,1)])
        B=np.clip(m[...,0],rs(N.min(0)[...,None],ww*4,hh*4,Image.NEAREST)[...,0],rs(N.max(0)[...,None],ww*4,hh*4,Image.NEAREST)[...,0])
        B=np.array(Image.fromarray(np.clip(B,0,255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(.8))).astype(float)
    A=np.clip((B-127.5)*(2.2 if m is None else 1.6)+127.5,0,255); return np.dstack([x,A])[P*4:-P*4,P*4:-P*4].round().astype(np.uint8)
H=1024
def rgba(px):
    v=np.maximum(px,0); c=np.stack([v&31,v>>5&31,v>>10&31],2); c=c<<3|c>>2
    return np.dstack([c,np.where(px>=0,255,0)]).astype(np.uint8)
def niveles(P):     # 0: nada la tapa; n: tapada por una de nivel n-1. Las que tocan a una tapada suben con ella: asi se amplian juntas
    n=len(P); Q=[]
    for x,y,w,h,hf,vf,px,hs in P: q=px[::-1] if vf else px; Q.append(q[:,::-1] if hf else q)
    lev=[0]*n; tapa=[False]*n; R=[(p[0],p[1],p[0]+p[2],p[1]+p[3]) for p in P]
    def cruce(i,j,g=0): a,b=R[i],R[j]; x0,y0,x1,y1=max(a[0],b[0]-g),max(a[1],b[1]-g),min(a[2],b[2]+g),min(a[3],b[3]+g); return (x0,y0,x1,y1) if x0<x1 and y0<y1 else None
    trozo=lambda i,c: Q[i][c[1]-R[i][1]:c[3]-R[i][1],c[0]-R[i][0]:c[2]-R[i][0]]
    for i in range(n):
        for j in range(i):
            c=cruce(i,j)
            if c: u,v=trozo(i,c),trozo(j,c); 
            if c and ((u>=0)&(v>=0)&(u!=v)).any(): lev[i]=max(lev[i],lev[j]+1); tapa[j]=True
    def toca(i,j):
        if cruce(i,j) or not cruce(i,j,1): return False
        a,b=R[i],R[j]
        if a[2]==b[0] or b[2]==a[0]:
            y0,y1=max(a[1],b[1]),min(a[3],b[3])
            if y0>=y1: return False
            u=Q[i][y0-a[1]:y1-a[1],-1 if a[2]==b[0] else 0]; v=Q[j][y0-b[1]:y1-b[1],0 if a[2]==b[0] else -1]
        else:
            x0,x1=max(a[0],b[0]),min(a[2],b[2])
            if x0>=x1: return False
            u=Q[i][-1 if a[3]==b[1] else 0,x0-a[0]:x1-a[0]]; v=Q[j][0 if a[3]==b[1] else -1,x0-b[0]:x1-b[0]]
        return bool(((u>=0)&(v>=0)).any())
    if any(lev):
        T=[(i,j) for i in range(n) for j in range(n) if i!=j and toca(i,j)]
        for _ in range(n):
            sube=[(i,lev[j]) for i,j in T if not tapa[i] and lev[i]<lev[j]]
            if not sube: break
            for i,l in sube: lev[i]=max(lev[i],l)
    return Q,lev
def trabajos():
    C=pickle.load(open(U+'celdas.pkl','rb')); J=[]; donde={}     # (imagen DS, [(hash,x,y,w,h,hf,vf)])
    N=[]
    for ic,(n,P) in enumerate(C):
        x0=min(p[0] for p in P); y0=min(p[1] for p in P); x1=max(p[0]+p[2] for p in P); y1=max(p[1]+p[3] for p in P)
        if x1-x0>512 or y1-y0>384: N.append(None)
        else: N.append((*niveles(P),x0,y0,x1,y1))
        for i,p in enumerate(P):
            if (p[6]>=0).any(): donde.setdefault(p[7],[]).append((ic,i))
    unicas=[0]*len(C)                          # de las celdas que comparten una pieza, la que tiene mas piezas solo suyas
    for hs,L in donde.items():
        if len({c for c,_ in L})==1: unicas[L[0][0]]+=1
    elige={}
    for hs,L in donde.items():
        c,i=max(L,key=lambda e:(N[e[0]] is not None,unicas[e[0]],-e[0],-e[1])); elige.setdefault(c,[]).append(i)
    for c in sorted(elige):
        P=C[c][1]
        if N[c] is None:
            for i in elige[c]: x,y,w,h,hf,vf,px,hs=P[i]; J.append((rgba(px),[(hs,0,0,w,h,0,0,px,'')]))
            continue
        Q,lev,x0,y0,x1,y1=N[c]
        for l in sorted({lev[i] for i in elige[c]}):
            cont=np.full((y1-y0,x1-x0),-1)
            for i in reversed(range(len(P))):
                if lev[i]<l: continue
                x,y,w,h=P[i][:4]; s=cont[y-y0:y-y0+h,x-x0:x-x0+w]; s[Q[i]>=0]=Q[i][Q[i]>=0]
            L=[]
            for i in elige[c]:
                if lev[i]!=l: continue
                x,y,w,h,hf,vf,px,hs=P[i]
                z=cont[y-y0:y-y0+h,x-x0:x-x0+w]
                if (z==Q[i]).all(): L.append((hs,x-x0,y-y0,w,h,hf,vf,px,''))
                elif (z[Q[i]>=0]==Q[i][Q[i]>=0]).all():      # entre sus huecos se ve otra: el color del conjunto, la silueta de ella sola
                    L.append((hs,x-x0,y-y0,w,h,hf,vf,px,'c')); J.append((rgba(px),[(hs,0,0,w,h,0,0,px,'a')]))
                else: J.append((rgba(px),[(hs,0,0,w,h,0,0,px,'')]))
            if L:
                J.append((rgba(cont),L))
    return J
def baldosas(px):  # huella de cada baldosa 8x8, como la calcula el motor; 0: lisa
    h,w=px.shape[0]//8,px.shape[1]//8; v=np.where(px<0,0x8000,px).astype('<u2').reshape(h,8,w,8).swapaxes(1,2).reshape(h*w,64)
    b=v.copy().view(np.uint8).reshape(h*w,128).astype(np.uint64); H=np.full(h*w,0xCBF29CE484222325^8<<32^8<<40,np.uint64)
    with np.errstate(over='ignore'):
        for i in range(128): H=(H^b[:,i])*np.uint64(0x100000001B3)
    H[(v==v[:,:1]).all(1)]=0; return H.reshape(h,w)
def hojas(J):     # varias imagenes por hoja: el ampliador va mucho mas deprisa
    o=sorted(range(len(J)),key=lambda i:-J[i][0].shape[0]); R=[]; x=y=fila=0; s=0
    for i in o:
        h,w=J[i][0].shape[0]+2*PAD,J[i][0].shape[1]+2*PAD
        if x+w>H: x=0; y+=fila; fila=0
        if y+h>H: s+=1; x=y=fila=0
        R.append((i,s,x,y)); x+=w; fila=max(fila,h)
    return R,s+1
def hoja_in(a):
    s,L=a; M=np.zeros((H,H,3),np.uint8)
    for im,x,y in L: q=pad(sangrar(im),'edge','edge',PAD).round().astype(np.uint8); M[y:y+q.shape[0],x:x+q.shape[1]]=q
    Image.fromarray(M).save(f'{U}in/{s:03d}.png'); M[:]=0
    for im,x,y in L: q=pad(im[...,3:].repeat(3,2).astype(float),'edge','edge',PAD).round().astype(np.uint8); M[y:y+q.shape[0],x:x+q.shape[1]]=q
    Image.fromarray(M).save(f'{U}in/m{s:03d}.png')
def png(q,ds):      # la ampliada y, debajo, los colores de la DS
    ph,pw=ds.shape; q[q[...,3]==0]=0; d=rgba(ds); d[d[...,3]==0]=0; b=io.BytesIO()
    Image.fromarray(np.concatenate([q,d.reshape(ph//4,pw*4,4)])).save(b,'PNG',compress_level=6); return b.getvalue()
def junta(a):
    hs,w,h,c,al,ds=a; c[...,3]=al[...,3]; return hs,w,h,png(c,ds)
def letras(im):     # donde hay letras: blanco y negro juntos, sin color. Ahi manda el segundo modelo, que no inventa grietas
    q=pad(sangrar(im),'edge','edge',PAD); al=pad(im[...,3:].astype(float),'edge','edge',PAD)[...,0]>0
    def ven(a,f,n): v=np.pad(a,n,mode='edge'); return f.reduce([v[n+j:v.shape[0]-n+j,n+i:v.shape[1]-n+i] for j in range(-n,n+1) for i in range(-n,n+1)])
    gris=ven(np.where(al,q.max(2)-q.min(2),0),np.maximum,1)<44; l=q.mean(2)
    m=gris&(ven(np.where(al,l,0),np.maximum,2)>215)&(ven(np.where(al,l,255),np.minimum,2)<60)
    g=Image.fromarray((m*255).astype(np.uint8)).filter(ImageFilter.MaxFilter(3)).resize((m.shape[1]*4,m.shape[0]*4),Image.BILINEAR); return np.array(g)/255.
def dos(s): f=lambda t:[np.array(Image.open(f'{U}{m}/{t}{s:03d}.png').convert('RGB')) for m in('realesrgan-x4plus-anime','realesr-animevideov3')]; return f(''),f('m')
def une(im,X,M,x,y):
    h,w=im.shape[0]+2*PAD,im.shape[1]+2*PAD; c=(slice(y*4,(y+h)*4),slice(x*4,(x+w)*4)); X,M=([z[c].astype(np.float32) for z in Z] for Z in (X,M)); v=.35+.65*letras(im)[...,None]
    return ampliar(im,((1-v)*X[0]+v*X[1]).astype(float),m=((1-v)*M[0]+v*M[1]).mean(2))
def hoja_out(a):
    s,L=a; R=[]; X,M=dos(s)
    for im,x,y,P in L:
        o=une(im,X,M,x,y)
        for hs,px,py,pw,ph,hf,vf,ds,m in P:
            q=o[py*4:(py+ph)*4,px*4:(px+pw)*4]; q=q[::-1] if vf else q; q=q[:,::-1] if hf else q; R.append((hs,pw,ph,q.copy() if m else png(q.copy(),ds),m,ds if m else None))
    return R
def fnv8(px):      # huella de cada baldosa 8x8, vectorizada; 0 = vacia
    h,w=px.shape[0]//8,px.shape[1]//8; v=np.where(px<0,0x8000,px.astype(int)).astype('<u2').reshape(h,8,w,8).swapaxes(1,2).reshape(h*w,64)
    b=v.view(np.uint8).reshape(h*w,128).astype(np.uint64); H=np.full(h*w,0xCBF29CE484222325^8<<32^8<<40,np.uint64)
    with np.errstate(over='ignore'):
        for i in range(128): H=(H^b[:,i])*np.uint64(0x100000001B3)
    H[(v==0x8000).all(1)]=0; return H.reshape(h,w)
def lista(): return [(n,p[:p.shape[0]//8*8]) for n,p in pickle.load(open(U+'bg.pkl','rb'))]
def sale(a):
    s,L=a; R=[]; X,M=dos(s)
    for i,im,x,y in L:
        q=une(im,X,M,x,y);
        c=im[im[...,3]>0][:,:3]
        if len(c) and (c==255).all(1).mean()>.6 and (c.max(1).astype(int)-c.min(1)).max()<12: q[...,:3]=np.clip(q[...,:3]+np.maximum(0,q[...,:3].astype(float)-205)*3,0,255).round()   # avisos en gris sobre blanco: sin la sombra tenue de las letras
        q[q[...,3]==0]=0
        if (q[...,3]==255).all(): q=q[...,:3]
        b=io.BytesIO(); Image.fromarray(q).save(b,'PNG',compress_level=7); R.append((i,b.getvalue()))
    return R
def iconos():
    J=trabajos(); R,n=hojas(J); por=[[] for _ in range(n)]
    for i,s,x,y in R: por[s].append((J[i][0],x,y,J[i][1]))
    with Pool(cuantos(8, 1)) as pool:
        if modo=='prep':
            os.makedirs(U+'in',exist_ok=True); [os.remove(U+'in/'+f) for f in os.listdir(U+'in')]
            pool.map(hoja_in,[(s,[(a,x,y) for a,x,y,_ in L]) for s,L in enumerate(por)]); print(len(J),'imagenes en',n,'hojas')
        else:
            R=[e for r in pool.imap_unordered(hoja_out,list(enumerate(por))) for e in r]; al={e[0]:e[3] for e in R if e[4]=='a'}
            E=[e[:4] for e in R if not e[4]]; print(len(al),'con silueta aparte')
            E=sorted(E+list(pool.imap_unordered(junta,[(*e[:4],al[e[0]],e[5]) for e in R if e[4]=='c'],16))); num={e[0]:i for i,e in enumerate(E)}; T=set()
            fn8=lambda px:[(int(h),cx,cy) for (cy,cx),h in np.ndenumerate(baldosas(px)) if h]
            for _,P in J:
                for p in P:
                    if p[3]*p[4]>=256: T.update((h,num[p[0]],cx,cy) for h,cx,cy in fn8(p[7]))
            T=sorted(T); off=12+20*len(E)+12*len(T)
            with open(U+'ui2d.pak','wb') as f:
                f.write(b'UI2E'+struct.pack('<II',len(E),len(T)))
                for hs,w,h,b in E: f.write(struct.pack('<QHHII',hs,w,h,off,len(b))); off+=len(b)
                f.write(b''.join(struct.pack('<QHBB',*t) for t in T))
                for e in E: f.write(e[3])
            print(len(E),'piezas',len(T),'baldosas',off>>20,'MB')
def fondos():
    V=lista(); J=[(rgba(p),None) for _,p in V]; R,n=hojas(J); por=[[] for _ in range(n)]
    for i,s,x,y in R: por[s].append((i,J[i][0],x,y))
    with Pool(cuantos(8, 1)) as pool:
        if modo=='prep': os.makedirs(U+'in',exist_ok=True); pool.map(hoja_in,[(s,[(a,x,y) for _,a,x,y in L]) for s,L in enumerate(por)]); print(len(V),'fondos',n,'hojas')
        else:
            B=dict(e for r in pool.imap_unordered(sale,list(enumerate(por))) for e in r); E=[]
            for i,(nm,p) in enumerate(V):
                for (cy,cx),h in np.ndenumerate(fnv8(p)):
                    if h: E.append((int(h),i,cx,cy))
            E.sort(); off=12+12*len(V)+12*len(E)
            with open(U+'bg2d.pak','wb') as f:
                f.write(b'BG2D'+struct.pack('<II',len(V),len(E)))
                for i,(nm,p) in enumerate(V): f.write(struct.pack('<HHII',p.shape[1],p.shape[0],off,len(B[i]))); off+=len(B[i])
                f.write(b''.join(struct.pack('<QHBB',*e) for e in E))
                for i in range(len(V)): f.write(B[i])
            print(len(V),'fondos',len(E),'baldosas',off>>20,'MB')
if __name__=='__main__': iconos() if que=='ui' else fondos()
