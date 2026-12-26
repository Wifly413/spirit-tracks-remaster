"""iconos.py <celdas.pkl> <ui2d.pak ampliado> <salida ui2d.pak> [piezas.pkl]: las piezas de los menús que se hacen aparte.
iconos.py <piezas.pkl>: dibuja por adelantado las de menus.py, que no necesitan nada.

Letras, botones y corazones (menus.py), mandos del tren y botón Menú (mandos.py), cartel de los lugares e iconos pequeños (tonos.py)."""
import io, json, os, pickle, struct, sys
sys.path[:0]=[os.path.dirname(os.path.abspath(__file__)),os.path.dirname(os.path.dirname(os.path.abspath(__file__)))]
from pathlib import Path
from multiprocessing import Pool
import numpy as np
from PIL import Image,ImageDraw,ImageFilter
import tonos
from hilos import cuantos
def abre(p):
    b=Path(p).read_bytes(); n,t=struct.unpack_from('<II',b,4); d={}
    for i in range(n): h,w,hh,o,l=struct.unpack_from('<QHHII',b,12+20*i); d[h]=(w,hh,o,l)
    return b,d
def cartel(b,d):
    """franjas exactas de la DS y adorno sin rayas"""
    R={}
    def pieza(h): w,hh,o,n=d[int(h,16)]; q=np.array(Image.open(io.BytesIO(b[o:o+n])).convert('RGBA')); return q[:hh*4],q[hh*4:].reshape(hh,w,4)
    for h in ('132ccd3677cd3b85','39f08777e92973a5'):
        hd,ds=pieza(h); assert (ds==ds[:,:1]).all()
        R[int(h,16)]=np.repeat(np.repeat(ds,4,0),4,1)
    h='39a5a43c2453cda3'; hd,ds=pieza(h); 
    S=8; k=4*S; im=Image.new('RGBA',(32*k,32*k)); dr=ImageDraw.Draw(im); P=lambda pts,c: dr.polygon([(x*k,y*k) for x,y in pts],fill=c)
    col=lambda x,y: tuple(int(v) for v in ds[y,x])
    tan,cre=col(31,16),col(31,9)
    for y in range(32):
        c=col(31,y) if not 8<=y<24 else tan
        if c[3]: dr.rectangle((20*k,y*k,32*k,(y+1)*k-1),fill=c)
    P([(27.6,9),(32,9),(32,13.4)],cre); P([(27.9,23),(32,23),(32,18.9)],cre)
    fondo=np.array(im.resize((128,128),Image.BOX)).astype(float)
    m=Image.new('L',(32*k,32*k),0); ImageDraw.Draw(m).polygon([(x*k,y*k) for x,y in [(0,0),(20.5,0),(20.5,7.9),(22.6,7.7),(23.5,7.8),(31.05,15.3),(31.4,16.4),(31.05,17.4),(23.9,24.5),(23.9,32),(0,32)]],fill=255)
    a=np.array(m.resize((128,128),Image.BOX)).astype(float)[...,None]/255
    z=hd*a+fondo*(1-a); al=np.maximum(hd[...,3],fondo[...,3]); z[...,3]=np.where(a[...,0]>=1,hd[...,3],al); R[int(h,16)]=z.round().clip(0,255).astype(np.uint8)
    return R
GOTA=((4.1,1.3),(6.7,1),(9.4,2.4),(11.7,4.6),(13.4,6.9),(14,9),(13.9,11.4),(12.9,13.4),(11,14.7),(8,15),(5,14.7),(3.1,13.4),(2.1,11.4),(2,9),(2.6,6.7),(3.6,4.8),(4,3))   # por fuera de la linea blanca, en puntos de la DS
FONDO=((2,14.5),(4.2,11.5),(6.3,9.3),(8.6,7.7),(11,7),(16,7.4),(16,18),(2,18)); LUZ=((3,-1),(6,-.5),(8.2,3.6),(9.6,6),(9.8,8),(8.6,10),(6.5,10.9),(0,11.2),(0,4))   # el fondo de las vacias y la luz de las llenas
def gota(q):
    """las lagrimas de luz: contorno negro, una linea blanca de grosor igual y dentro las zonas y los tonos de la DS. Los puntos de transicion que la DS pone junto a la linea salian como manchas"""
    if q[0,4,:3].max()>8 or not q[0,4,3]: I,pal=tonos.indices(np.pad(q,((2,2),(2,2),(0,0)),'constant')); return tonos.color(tonos.zonas(I,len(pal),(9,7,5),.03),pal,2.0)[8:-8,8:-8]   # las pequenas, sin contorno
    K=16; N=20*K; y,x=(np.mgrid[:N,:N]+.5)/K-2; t=np.linspace(0,1,16,endpoint=False)[:,None]
    def curva(p):
        p=np.array(p,float); C=[]
        for i in range(len(p)): a,b,d,e=p[i-1],p[i],p[(i+1)%len(p)],p[(i+2)%len(p)]; C.append(b+t/2*(d-a)+t**2*(a-2.5*b+2*d-e/2)+t**3*(1.5*(b-d)+(e-a)/2))
        return np.concatenate(C)
    def zona(p): im=Image.new('1',(N,N)); ImageDraw.Draw(im).polygon([tuple(z) for z in (curva(p)+2)*K],fill=1); return np.array(im)
    M=np.full((N,N),2); r=np.min([np.hypot(x-a,y-b) for a,b in curva(GOTA)],0); T=[(0,0),(4,0),(4,2),(8,12)]   # de que punto de la DS sale cada tono: contorno, linea y fondo
    if (q[7,5]!=q[5,6]).any(): T+=[(5,10),(5,6),(5,7)]; M[:]=3; M[zona(LUZ)]=4; M[np.hypot(x-5.6,y-8)<2.1]=5; M[np.hypot(x-5.9,y-8)<1]=6
    else: T+=[(6,5)]; M[:]=4; M[zona(FONDO)]=3
    M[r<1.08]=2; M=np.where(zona(GOTA),M,r<1).astype(int); pal=np.array([[0,0,0]]+[q[b,a,:3] for a,b in T[1:]],float); return tonos.color(M,pal,2.0)[8:-8,8:-8]
def pequeno(a):
    H,w,h,px,modo=a; q=tonos.ds(px,w,h); z=gota(q) if modo=='gotas' else tonos.haz(q)
    if modo=='pequenos': m=Image.fromarray(q[...,3]).filter(ImageFilter.MaxFilter(3)).resize((w*4,h*4),0); z[np.array(m)==0]=0; z[z[...,3]==0]=0
    return H,z
def escribe(b,d,R,sal):
    assert R.keys()<=d.keys(); cab=bytearray(b[:min(p[2] for p in d.values())]); dat=bytearray()
    for i,(k,(w,h,o,n)) in enumerate(d.items()):
        z=b[o:o+n]
        if k in R: ds=np.array(Image.open(io.BytesIO(z)).convert('RGBA'))[4*h:]; f=io.BytesIO(); Image.fromarray(np.vstack([R[k],ds])).save(f,'PNG'); z=f.getvalue()
        struct.pack_into('<II',cab,24+20*i,len(cab)+len(dat),len(z)); dat.extend(z)
    Path(sal).write_bytes(cab+dat)
if __name__=='__main__':
    import menus, mandos
    if len(sys.argv)==2: Path(sys.argv[1]).write_bytes(pickle.dumps(menus.build_all_pieces())); sys.exit()
    C=pickle.load(open(sys.argv[1],'rb')); piezas=pickle.loads(Path(sys.argv[4]).read_bytes()) if len(sys.argv)>4 else menus.build_all_pieces()
    tmp=Path(sys.argv[3]).with_suffix('.menus'); menus.patch_ui2d_pak(Path(sys.argv[2]),tmp,piezas); b,d=abre(tmp); R=dict(mandos.pinta(C,(b,d))); R.update(cartel(b,d))
    L=json.loads(Path(__file__).with_name('datos').joinpath('iconos.json').read_text()); q={int(h,16):n for n in L for h in L[n]}; v={}
    for _,P in C:
        for x,y,w,h,hf,vf,px,H in P:
            if H in q and H not in v: v[H]=(H,w,h,px,q[H])
    assert v.keys()==q.keys(), 'faltan iconos'
    with Pool(cuantos(8,1)) as pool: R.update(pool.map(pequeno,v.values(),8))
    escribe(b,d,R,sys.argv[3]); tmp.unlink(); print(len(R),'piezas aparte de',len(d))
