# base4x.py prep <tex> <lista> <carpeta>  /  base4x.py post <tex> <carpeta> <modelo:peso,...> <salida>
# La primera version 4x de cada textura: el agrandado de Real-ESRGAN, corregido para que al reducirlo vuelva a dar la de la DS.
# <tex> es la salida de extraer.py. PARTE=k/n reparte el trabajo.
import sys,os,json,numpy as np
from PIL import Image
TEX=sys.argv[2]; O=TEX+'/orig/'; PAD=16; del sys.argv[2]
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
def modo(x,ax):   # 'wrap' si la textura casa consigo misma en ese eje
    x=np.moveaxis(x,ax,0); cos=np.abs(x[0]-x[-1]).mean(); den=np.abs(np.diff(x,axis=0)).mean(axis=tuple(range(1,x.ndim)))
    return 'wrap' if cos<=max(np.percentile(den,85)*1.25,4) else 'symmetric'
def modo_alfa(al,ax,m):   # la transparencia solo da la vuelta si los dos bordes opuestos casan de verdad; si no, se prolonga el propio borde
    x=np.moveaxis(al[...,0],ax,0)
    if x[0].max()==0 or x[-1].max()==0: return 'edge'   # (un borde vacio no se continua en el opuesto)
    return m if m!='wrap' or (np.abs(x[0]-x[-1])>64).mean()<=0.25 else 'edge'
def pad(x,my,mx,p):
    o=lambda ax:(p,p) if ax else (0,0)
    x=np.pad(x,[(p,p),(0,0)]+[(0,0)]*(x.ndim-2),mode=my); return np.pad(x,[(0,0),(p,p)]+[(0,0)]*(x.ndim-2),mode=mx)
def rs(x,w,h,k): return np.stack([np.array(Image.fromarray(x[...,c].astype(np.float32),'F').resize((w,h),k)) for c in range(x.shape[2])],2)
if sys.argv[1]=='prep':
    L=[l.strip() for l in open(sys.argv[2])]; d=sys.argv[3]; os.makedirs(d+'/in',exist_ok=True); J={}
    for h in L:
        a=np.array(Image.open(O+h+'.png').convert('RGBA')); rgb=sangrar(a); my,mx=modo(rgb,0),modo(rgb,1)
        Image.fromarray(pad(rgb,my,mx,PAD).round().astype(np.uint8)).save(f'{d}/in/{h}.png'); J[h]=(my,mx)
    json.dump(J,open(d+'/modos.json','w')); print(len(L))
else:
    d,mod,out=sys.argv[2:5]; os.makedirs(out,exist_ok=True); J=json.load(open(d+'/modos.json'))
    fm=json.load(open(TEX+'/indice.json'))
    k,n=map(int,os.environ.get('PARTE','0/1').split('/'))
    for h,(my,mx) in sorted(J.items())[k::n]:
        a=np.array(Image.open(O+h+'.png').convert('RGBA')); H,W=a.shape[:2]; P=PAD
        x=0
        for m in mod.split(','):
            n,k=m.split(':'); x=x+float(k)*np.array(Image.open(f'{d}/{n}/{h}.png').convert('RGB')).astype(float)
        lo=pad(sangrar(a),my,mx,P); hh,ww=lo.shape[:2]
        if min(H,W)<=8: x=rs(lo,ww*4,hh*4,Image.BICUBIC)   # tan pequena que los modelos solo inventan
        for _ in range(2):      # fidelidad: al reducirla vuelve a dar los colores de la original
            g=lambda z:rs(rs(z,ww//2,hh//2,Image.BOX),ww*4,hh*4,Image.BICUBIC)
            x=x+g(lo)-g(x)
        # nada que no estuviera: cada color entre el mas oscuro y el mas claro de los texeles vecinos (con un pequeno margen)
        v=np.pad(lo,((1,1),(1,1),(0,0)),mode='edge'); N=np.stack([v[1+i:1+i+hh,1+j:1+j+ww] for i in(-1,0,1) for j in(-1,0,1)])
        mg=float(os.environ.get('MARGEN','10')); x=np.clip(x,rs(N.min(0),ww*4,hh*4,Image.BILINEAR)-mg,rs(N.max(0),ww*4,hh*4,Image.BILINEAR)+mg)
        x=np.clip(x,0,255)[P*4:-P*4,P*4:-P*4]
        a3=a[...,3:].astype(float); al=pad(a3,modo_alfa(a3,0,my),modo_alfa(a3,1,mx),P); A=rs(al,ww*4,hh*4,Image.BICUBIC)[P*4:-P*4,P*4:-P*4,0]
        dur=h not in fm or fm[h][0][3] not in(1,6)
        if dur and (a[...,3]<255).any():
            from PIL import ImageFilter
            B=np.array(Image.fromarray(np.clip(rs(al,ww*4,hh*4,Image.BICUBIC)[...,0],0,255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(1.6)))[P*4:-P*4,P*4:-P*4].astype(float)
            A=np.clip((B-127.5)*2.2+127.5,0,255)
        elif dur: A=np.full(A.shape,255.)
        Image.fromarray(np.dstack([x,np.clip(A,0,255)]).round().astype(np.uint8)).save(f'{out}/{h}.png')
    print(mod,len(J))
