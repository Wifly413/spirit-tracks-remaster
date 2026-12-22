"""iconos.py <celdas.pkl> <ui2d.pak ampliado> <salida ui2d.pak>: las piezas de los menús que se hacen aparte.

Letras, botones y corazones (menus.py), mandos del tren y botón Menú (mandos.py), cartel de los lugares e iconos pequeños (tonos.py)."""
import io, json, os, pickle, struct, sys
sys.path[:0]=[os.path.dirname(os.path.abspath(__file__)),os.path.dirname(os.path.dirname(os.path.abspath(__file__)))]
from pathlib import Path
from multiprocessing import Pool
import numpy as np
from PIL import Image,ImageDraw,ImageFilter
import tonos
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
def gota(q):                            # las gotas, con el borde más liso
    I,pal=tonos.indices(np.pad(q,((2,2),(2,2),(0,0)),'constant')); return tonos.color(tonos.zonas(I,len(pal),(9,7,5),.03),pal,2.0)[8:-8,8:-8]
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
    C=pickle.load(open(sys.argv[1],'rb')); import menus, mandos
    tmp=Path(sys.argv[3]).with_suffix('.menus'); menus.patch_ui2d_pak(Path(sys.argv[2]),tmp,menus.build_all_pieces()); b,d=abre(tmp); R=dict(mandos.pinta(C,(b,d))); R.update(cartel(b,d))
    L=json.loads(Path(__file__).with_name('datos').joinpath('iconos.json').read_text()); q={int(h,16):n for n in L for h in L[n]}; v={}
    for _,P in C:
        for x,y,w,h,hf,vf,px,H in P:
            if H in q and H not in v: v[H]=(H,w,h,px,q[H])
    assert v.keys()==q.keys(), 'faltan iconos'
    with Pool(max(1,min(8,(os.cpu_count() or 4)-2))) as pool: R.update(pool.map(pequeno,v.values(),8))
    escribe(b,d,R,sys.argv[3]); tmp.unlink(); print(len(R),'piezas aparte de',len(d))
