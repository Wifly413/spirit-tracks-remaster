"""tonos.py: el dibujo de la DS tal cual, a más resolución. Nada se redibuja: cada zona de color conserva su sitio y su color;
solo se alisan los escalones de sus bordes."""
import base64, io
from functools import lru_cache
import numpy as np
from PIL import Image, ImageFilter
def gauss(a,s):
    r=int(3*s+1); k=np.exp(-.5*(np.arange(-r,r+1)/s)**2); k/=k.sum(); k=k.astype(np.float32)
    for ax in (0,1):
        p=np.pad(a,[(r,r) if i==ax else (0,0) for i in range(a.ndim)],'edge'); o=np.zeros_like(a)
        for i,w in enumerate(k): o+=w*(p[i:i+a.shape[0]] if ax==0 else p[:,i:i+a.shape[1]])
        a=o
    return a
def epx(L):                             # Scale2x sobre índices: une las diagonales
    p=np.pad(L,1,'edge'); A,B,C,D,P=p[:-2,1:-1],p[1:-1,2:],p[1:-1,:-2],p[2:,1:-1],L
    o=np.repeat(np.repeat(L,2,0),2,1); ok=(A!=D)&(C!=B)
    o[0::2,0::2]=np.where(ok&(C==A),A,P); o[0::2,1::2]=np.where(ok&(A==B),B,P)
    o[1::2,0::2]=np.where(ok&(D==C),C,P); o[1::2,1::2]=np.where(ok&(B==D),D,P)
    return o
def indices(q):                         # RGBA de DS -> índices y paleta (0 = transparente)
    v=np.where(q[...,3]>0,(q[...,0].astype(int)<<16|q[...,1].astype(int)<<8|q[...,2])+1,0)
    pal,L=np.unique(v,return_inverse=True); L=L.reshape(v.shape)
    if pal[0]!=0: pal=np.r_[0,pal]; L=L+1
    return L,np.array([[(c-1)>>16&255,(c-1)>>8&255,(c-1)&255] if c else [0,0,0] for c in pal],float)
def zonas(L,n,sig=(5.5,4.5,3.5),ancla=.10,K=16):
    M=L
    for _ in range(K.bit_length()-1): M=epx(M)
    base=np.repeat(np.repeat(L,K,0),K,1)
    c=np.abs((np.arange(K)+.5)/K-.5)*2; pes=np.clip(1-np.maximum(c[:,None],c[None]),0,1)**.8
    pes=np.tile(pes,L.shape).astype(np.float32)*ancla*2       # el centro de cada píxel tira de su color: no se pierden detalles
    for s in sig:
        S=np.stack([gauss((M==i).astype(np.float32),s)+(base==i)*pes for i in range(n)],-1); M=S.argmax(-1)
    return M
def color(M,pal,mezcla=0,umbral=95,K=16):
    """mezcla>0: los tonos vecinos de un mismo material se funden un poco; los bordes entre materiales, no."""
    rgb=pal[M].astype(np.float32); a=(M>0).astype(np.float32)
    if mezcla:
        n=len(pal); W=np.stack([gauss((M==i).astype(np.float32),mezcla) for i in range(n)],-1)
        d=np.abs(pal[:,None]-pal[None]).sum(-1); sim=np.clip(1-d/umbral,0,1); sim[0]=0; sim[:,0]=0; sim[0,0]=1
        w=W*sim[M]; rgb=(w@pal.astype(np.float32))/np.maximum(w.sum(-1,keepdims=True),1e-6)
    pm=np.dstack([rgb*a[...,None],a*255]); f=K//4; h,w=a.shape
    pm=pm.reshape(h//f,f,w//f,f,4).mean((1,3)); al=pm[...,3:]
    return np.dstack([np.where(al>0,pm[...,:3]*255/np.maximum(al,1),0),al]).round().clip(0,255).astype(np.uint8)
# --- iconos pequeños
def ds(px,w,h):
    v=np.asarray(px).reshape(h,w); q=np.dstack([((v>>s)&31)*255//31 for s in (0,5,10)]+[(v>=0)*255]).astype(np.uint8); q[v<0]=0; return q
def haz(q):
    e=[q[0,:,3],q[-1,:,3],q[:,0,3],q[:,-1,3]]          # lados llenos: la pieza sigue en la de al lado, no se redondea
    Q=np.pad(q,((2,2),(2,2),(0,0)),'constant')
    if (e[0]>0).mean()>.7: Q[:2]=Q[2:3]
    if (e[1]>0).mean()>.7: Q[-2:]=Q[-3:-2]
    if (e[2]>0).mean()>.7: Q[:,:2]=Q[:,2:3]
    if (e[3]>0).mean()>.7: Q[:,-2:]=Q[:,-3:-2]
    I,pal=indices(Q); M=zonas(I,len(pal),sig=(4.5,3.5,2.8),ancla=.16); return color(M,pal,2.0)[8:-8,8:-8]
# --- relleno de un material con los tonos que la DS tiene ahí, para los dibujos de mandos.py
def hexa(c): return [int(c[i:i+2],16) for i in (0,2,4)]
@lru_cache(None)
def _mat(buf,shape,cols,mezcla,mask,mota,sig):
    q=np.frombuffer(buf,np.uint8).reshape(shape); rgb=q[...,:3].astype(int)
    pal=np.array([hexa(c) for c in cols.split()]); D=np.abs(rgb[:,:,None]-pal[None,None]).sum(-1)
    ok=(D.min(-1)<=26)&(q[...,3]>99); den=ok&np.frombuffer(mask,bool).reshape(shape[:2]); ok=den if den.any() else ok   # los píxeles del borde no cuentan: son mezcla
    if not ok.any(): return None
    L=D.argmin(-1)+1; L=np.where(ok,L,0); H0,W0=L.shape; visto=np.zeros_like(L,bool)      # motas sueltas fuera
    for y0 in range(H0):
        for x0 in range(W0):
            if visto[y0,x0] or not L[y0,x0]: continue
            pila=[(y0,x0)]; visto[y0,x0]=1; g=[]
            while pila:
                y,x=pila.pop(); g.append((y,x))
                for a,b in ((y+1,x),(y-1,x),(y,x+1),(y,x-1)):
                    if 0<=a<H0 and 0<=b<W0 and not visto[a,b] and L[a,b]==L[y0,x0]: visto[a,b]=1; pila.append((a,b))
            if len(g)<mota: 
                for y,x in g: L[y,x]=0
    if not L.any(): return None
    m=3; L=np.pad(L,m)          # lo que no es del material se rellena con lo más cercano
    yy,xx=np.nonzero(L); h,w=L.shape; Y,X=np.mgrid[:h,:w]
    d=((Y[...,None]-yy)**2+(X[...,None]-xx)**2+(np.arange(len(yy))*1e-6)); i=d.argmin(-1); L=L[yy[i],xx[i]]
    p=np.vstack([[0,0,0],pal]).astype(float); M=zonas(L,len(p),sig=sig,ancla=.04,K=8)
    W=np.stack([gauss((M==k).astype(np.float32),mezcla*8) for k in range(len(p))],-1); im=(W@p.astype(np.float32))/W.sum(-1,keepdims=True)
    im=im[m*8:-m*8,m*8:-m*8].round().clip(0,255).astype(np.uint8); o=io.BytesIO(); Image.fromarray(im).save(o,'PNG'); return base64.b64encode(o.getvalue()).decode()
Q=None; n_=0
def ctx(a): global Q; Q=np.ascontiguousarray(a)
dib=None
def dentro(path,t,h,w,e):
    a=dib(w,h,f'<path d="{path}" transform="{t}" fill="#ffffff"/>').getchannel('A').filter(ImageFilter.MinFilter(int(e*4)*2+1)); return np.asarray(a,float).reshape(h,4,w,4).mean((1,3))>120
def F(path,cols,t='',mezcla=.3,e=1.,mota=4,sig=(3.4,3.,2.6)):          # figura limpia rellena con los tonos que la DS tiene ahí
    global n_; n_+=1; h,w=Q.shape[:2]; g=_mat(Q.tobytes(),Q.shape,cols,mezcla,dentro(path,t,h,w,e).tobytes(),mota,sig)
    if g is None: return f'<g transform="{t}"><path d="{path}" fill="#{cols.split()[0]}"/></g>'
    return f'<clipPath id="k{n_}"><path d="{path}" transform="{t}"/></clipPath><image clip-path="url(#k{n_})" width="{w}" height="{h}" preserveAspectRatio="none" href="data:image/png;base64,{g}"/>'
def RR(x,y,w,h,r=0): return f'M{x+r} {y}H{x+w-r}Q{x+w} {y} {x+w} {y+r}V{y+h-r}Q{x+w} {y+h} {x+w-r} {y+h}H{x+r}Q{x} {y+h} {x} {y+h-r}V{y+r}Q{x} {y} {x+r} {y}Z'
