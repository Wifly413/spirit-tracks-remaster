"""mandos.py: los mandos del tren y el botón Menú, dibujados otra vez encima de los de la DS (cada forma en su sitio y con sus tonos), a 4x.

Son dibujos vectoriales; los pinta resvg. pinta(celdas, pak) devuelve {huella: imagen}."""
import io
import numpy as np
import resvg_py
from PIL import Image,ImageFilter
import tonos as relleno
from tonos import F,RR,ctx
CELDAS=['English/Screen/Layout/CmnM.bin:17:18:10:0',
        'English/Screen/Layout/CmnM.bin:17:18:10:1',
        'English/Screen/Layout/CmnM.bin:17:18:10:2',
        'English/Screen/Layout/CmnM.bin:31:32:10:2',
        'English/Screen/Layout/CmnM.bin:31:32:10:3',
        'English/Screen/Layout/CmnM_L.bin:18:14:0:0',
        'Spanish/Screen/Layout/CmnM.bin:17:18:10:1',
        'Spanish/Screen/Layout/CmnM.bin:17:18:10:2',
        'Spanish/Screen/Layout/CmnM.bin:31:32:10:2',
        'Spanish/Screen/Layout/CmnM.bin:31:32:10:3',
        'Screen/Layout/TrainM_L.bin:3:4:6:0',
        'Screen/Layout/TrainM_L.bin:3:4:6:1',
        'Screen/Layout/TrainM_L.bin:3:4:6:2',
        'Screen/Layout/TrainM_L.bin:3:4:6:3',
        'Screen/Layout/TrainM_L.bin:3:4:6:4',
        'Screen/Layout/TrainM_L.bin:3:4:6:5',
        'Screen/Layout/TrainM_L.bin:3:4:6:6',
        'Screen/Layout/TrainM_L.bin:3:4:10:1',
        'Screen/Layout/TrainM_L.bin:3:4:10:2',
        'Screen/Layout/TrainM_L.bin:3:4:10:3',
        'Screen/Layout/TrainM_L.bin:3:4:10:4',
        'Screen/Layout/TrainM_L.bin:3:4:10:6',
        'Screen/Layout/TrainM_L.bin:18:19:6:0',
        'Screen/Layout/TrainM_L.bin:18:19:6:2',
        'Screen/Layout/TrainM_L.bin:18:19:6:3',
        'Screen/Layout/TrainM_L.bin:18:19:6:5',
        'Screen/Layout/TrainM_L.bin:18:19:6:7',
        'Screen/Layout/TrainM_L.bin:18:19:6:8',
        'Screen/Layout/TrainM_L.bin:18:19:6:13',
        'Screen/Layout/TrainM_L.bin:18:19:6:14',
        'Screen/Layout/TrainM_L.bin:18:19:6:15',
        'Screen/Layout/TrainM.bin:8:9:6:0',
        'Screen/Layout/TrainM.bin:8:9:6:1',
        'Screen/Layout/TrainM.bin:8:9:6:2',
        'Screen/Layout/TrainM.bin:8:9:6:3',
        'Screen/Layout/TrainM.bin:8:9:6:4',
        'Screen/Layout/TrainM.bin:8:9:6:5']
PIEZAS={}
def split(b,p):
    w,h,o,n=p; q=np.array(Image.open(io.BytesIO(b[o:o+n])).convert('RGBA')); return q[:4*h],q[4*h:].reshape(h,w,4)
def clamp_to_ds_reach(q,ds):   # nada se sale más de un punto de la silueta de la DS
    a=Image.fromarray(ds[...,3]).filter(ImageFilter.MaxFilter(3)); q=np.array(q); q[np.array(a.resize((a.width*4,a.height*4),0))==0]=0; q[q[...,3]==0]=0; return q
def describe(n):
    P=D[n]; x0=min(p[0] for p in P); y0=min(p[1] for p in P); x1=max(p[0]+p[2] for p in P); y1=max(p[1]+p[3] for p in P)
    return dict(celda=n,ancho=x1-x0,alto=y1-y0,piezas=[dict(x=p[0]-x0,y=p[1]-y0,w=p[2],h=p[3],hf=p[4],vf=p[5],hash='%016x'%p[7]) for p in P])
def color(c):return 'none' if not c else 'url(#'+c[1:]+')' if c.startswith('@') else '#'+c
def style(f,s='',w=1,a=1):return f'fill="{color(f)}" stroke="{color(s)}" stroke-width="{w}" opacity="{a}"'
def P(path,*args):return f'<path d="{path}" {style(*args)}/>'
def L(path,s,w=.4,a=1):return P(path,'',s,w,a)
def R(x,y,w,h,r,*args):return f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{r}" {style(*args)}/>'
def O(x,y,w,h,*args):return f'<ellipse cx="{x}" cy="{y}" rx="{w}" ry="{h}" {style(*args)}/>'
def G(t,z):return f'<g transform="{t}">{z}</g>'
def grad(name,colors,hor=False):
    return f'<linearGradient id="{name}" x2="{int(hor)}" y2="{int(not hor)}">'+''.join(f'<stop offset="{i/(len(colors.split())-1)}" stop-color="#{c}"/>'for i,c in enumerate(colors.split()))+'</linearGradient>'
def draw(w,h,z):
    svg=f'<svg xmlns="http://www.w3.org/2000/svg" width="{w*12}" height="{h*12}" viewBox="0 0 {w} {h}" stroke-linecap="round" stroke-linejoin="round"><defs>{defs}</defs>{z}</svg>'
    return Image.open(io.BytesIO(bytes(resvg_py.svg_to_bytes(svg_string=svg,skip_system_fonts=True)))).convert('RGBA').resize((w*4,h*4),Image.Resampling.LANCZOS)
def put(k,im):
    key=next(int(p['hash'],16)for j in J for p in j['piezas'] if p['hash'].startswith(k)) if len(k)<16 else int(k,16)
    old,ds=split(b,d[key]);assert old.shape==np.array(im).shape
    q=clamp_to_ds_reach(im,ds)
    lost=np.asarray(im)[...,3].astype(int)-q[...,3]
    if (lost>32).any():
        # Atenúa escalones cerca del límite permitido sin tocar las costuras de recorte.
        alpha=Image.fromarray(q[...,3])
        mask=Image.fromarray((lost>32).astype(np.uint8)*255).filter(ImageFilter.MaxFilter(9))
        smooth=alpha.filter(ImageFilter.GaussianBlur(1.2))
        a=np.array(Image.composite(smooth,alpha,mask))
        q[...,3]=np.minimum(q[...,3],a)
        q[q[...,3]==0]=0
    PIEZAS[key]=q
def crop(im,x,y,w,h):return im.crop((4*x,4*y,4*(x+w),4*(y+h)))
def cut(i,z,start=0,end=None):
    j=J[i];im=draw(j['ancho'],j['alto'],z)
    for p in j['piezas'][start:end]:
        q=crop(im,*[p[n]for n in ('x','y','w','h')])
        if p['hf']:q=q.transpose(0)
        if p['vf']:q=q.transpose(1)
        put(p['hash'],q)
defs=grad('brass','fff998 ffda15 ffc606 ffb607 dc7304')+grad('edge','ffef6d eb8608 ad4208')+grad('hole','340c0a 64200b 8e410b')+grad('amber','ffdf65 e89023 a45211 7b290a')+grad('collar','6c1b09 a84412 dc8129 b05114 8e2e0c 64190a 481006')+grad('band','728d00 c4ee14 e2ff44 b4da06 9ece00 729700 446205')+grad('wood','693008 99400c c97a1e eaa335 c77a21 a5420d 822906 682008',True)
signs=['M0 -4.7L4.15 .25H1.95L4.25 3.25H1.15V4.7H-1.15V3.25H-4.25L-1.95 .25H-4.15Z',
'M-4.2 3.35L-.75 -3.68L4.25 2.72L-2.85 2.72Z',
'M-4 -3.6H4V-.6H-4ZM-4 .45H4V3.45H-4Z',
'M-3.85 -3L-1.25 -1.4H1.25L3.85 -3L3.4 1.15L1.9 2.8L0 3.4L-1.9 2.8L-3.4 1.15Z']
defs+=grad('tab','a75925 85431d 7a3918 723119 6e3119')+grad('lime','c2f71a b9ed02 9ae200 95e000 b1ec02 85c407')+grad('letter','ffffff ffffff ffffff fffdf9 d2c9c4')+grad('pressed','ff9c15 ff7900 e55300')+grad('orange','ffb621 ff8609 ff9d16 ff7908')
def menu():
    frame='M.53 26V6.05Q.65 .55 6.85 .55H49Q54.45 .55 54.45 6.05V26Z'
    z=P(frame,'@tab','1b0c08',1.06)
    z+=L('M1.5 22V6.68Q1.5 1.55 6.85 1.55H48Q53.5 1.55 53.5 6.68V22','f58b13',1.09)
    z+=L('M1.56 7.3Q1.08 1.47 7.85 1.54','ffce42',1.14)+L('M2.08 4.12Q2.62 2.45 4.86 1.86','fff8cc',1.32)
    z+=L('M3 9Q3.88 4 14 4.43Q18 4.7 22 3 M2.91 10.77Q8 5 13.05 5.94 M2.89 17.68Q8.64 21.97 16.61 20.48 M5.3 20.83Q10.4 22.8 18.5 22.17','54200c',.48,.78)
    z+=L('M4 6.76Q6.3 3.06 15 3.5 M3.1 16.01Q7.22 20.78 14.62 19.86 M3.4 20.1L8.7 21.6','bc621e',.5)
    z+=R(1.95,22.94,43,2,0,'743218')
    z+=O(27.5,13.07,21.88,9.52,'5f2309')+O(27.5,13.09,21.33,9.01,'@lime','668005',.55)
    z+=P('M7.1 12.26Q11 4.24 27.5 4.4Q44 4.24 47.9 12.26Q43.2 6.8 27.5 6.63Q11 6.8 7.1 12.26','c0f711')
    z+=L('M12.57 7.19Q18.4 4.61 27.5 4.7Q36.6 4.61 42.43 7.19','e5ff55',.53)
    z+=P('M8.25 16.23Q16 20 27.5 19.82Q39 20 46.75 16.23Q41.26 21.72 27.5 21.67Q13.74 21.72 8.25 16.23','a6e900')
    q=draw(55,24,z)
    put('d05602',crop(q,0,0,32,16))
    for k in ['87a58','27f743f193d5ed66']:put(k,crop(q,0,16,32,8))
    # Contornos Bézier dibujados en coordenadas DS.
    menu=['M1.02 11.84L1.83 4.08Q2.59 3.79 3.73 4.05L5.48 8.27L7.23 3.91Q8.3 3.77 9 4.08L9.87 11.83L7.6 11.97L7.26 7.75L6 10.73L4.76 10.68L3.53 7.79L3.2 11.99Z',
    'M17.34 9.02L13.03 9.24Q13.13 10.5 14.62 10.44Q15.59 10.44 16.35 9.78L17.24 11.15Q16.18 12.31 14.03 12.08Q10.61 11.86 10.85 8.27Q11.02 4.89 14.41 4.88Q17.79 4.96 17.34 9.02Z M13.04 7.87L15.26 7.75Q15.14 6.43 14.22 6.44Q13.18 6.42 13.04 7.87Z',
    'M18.3 11.99L18.16 5.22L20.14 5.01L20.25 5.75Q21.1 4.83 22.47 4.96Q24.77 5.13 24.44 8.86L24.41 11.93L22.22 12L22.22 7.99Q22.2 6.93 21.36 6.93Q20.31 6.92 20.34 8.28L20.48 11.87Z',
    'M25.43 5.16L27.61 5.02L27.55 8.61Q27.43 10 28.5 10.06Q29.56 10.16 29.42 8.63L29.28 5.02L31.27 5.11L31.36 11.77L29.49 11.95L29.35 11.31Q28.5 12.33 26.98 11.92Q25.15 11.47 25.39 8.17Z']
    accent='M27.3 3.32L29.36 .9L30.61 2.1L28.42 4.01Z'
    ruta=['M.95 11L1.1 3.09Q3.6 2.73 5.4 3.14Q7.11 3.61 6.97 5.95Q6.91 7.78 5.64 8.28L7.13 10.79L4.89 11.04L3.65 8.59L2.99 8.73L3.17 10.94Z M3.01 4.77L3 7.02Q5.14 7.03 5.07 5.93Q5.07 4.59 3.01 4.77Z',
    'M7.97 5.14L9.97 4.93L9.89 8.33Q9.85 9.5 10.72 9.43Q11.49 9.43 11.42 8.25L11.32 5.03L13.14 5L13.27 10.91L11.68 11.08L11.49 10.51Q10.41 11.29 9.35 11Q7.74 10.7 7.96 8.02Z',
    'M14.11 3.14L16.03 2.96L16.04 4.88L17.37 4.78L17.41 6.34L16.02 6.45L16.11 8.87Q16.21 9.62 17.31 9.31L17.54 10.86Q14.32 11.62 14.25 9.07Z',
    'M18.04 4.81Q22.72 3.43 22.6 6.47L22.58 9.26L23.39 9.34L23.27 10.84L21.68 10.97L21.22 10.48Q20.33 11.26 19.25 11.02Q17.61 10.84 17.83 8.6Q18 6.76 20.92 6.93Q21.15 5.49 18.31 6.36Z M20.91 8.09Q19.45 7.97 19.51 8.91Q19.41 9.69 20.26 9.58Q21.14 9.5 20.91 8.09Z']
    route=['M.82 12L1 4.15Q5.45 3.04 5.19 6.81Q5.11 8.85 4.15 9L5.48 11.86L3.95 12L2.78 9.29H2.28L2.33 11.89Z M2.23 5.37L2.27 7.88Q3.96 7.88 3.84 6.58Q3.9 5.13 2.23 5.37Z',
    'M5.88 9.19Q5.72 5.7 8.08 5.78Q10.62 5.85 10.35 9.22Q10.43 12.25 8.14 12.11Q5.72 12.16 5.88 9.19Z M7.25 9Q7.19 10.79 8.14 10.77Q9 10.78 8.96 8.95Q9.04 7.12 8.06 7.14Q7.19 7.11 7.25 9Z',
    'M10.97 6.14L12.38 5.98L12.32 9.48Q12.19 10.73 13.03 10.66Q13.75 10.7 13.79 9.36L13.68 6.1L15.02 5.98L15.12 11.9L13.9 12L13.84 11.54Q13.29 12.26 12.14 12.03Q10.91 11.8 10.96 10.23Z',
    'M15.78 4.21L17.25 4.03L17.25 5.99L18.47 5.9L18.44 7.26L17.22 7.32L17.28 9.96Q17.28 10.87 18.54 10.57L18.56 11.96Q15.8 12.58 15.88 10.09Z',
    'M23.24 9.32L20.49 9.43Q20.55 11.57 22.81 10.28L23.18 11.59Q19.18 13.4 19.03 9.21Q18.92 5.86 21.21 5.92Q23.61 5.7 23.24 9.32Z M20.47 8.38L22 8.27Q22.06 7.13 21.25 7.14Q20.49 7.12 20.47 8.38Z']
    def letters(paths,pressed,shadow,width):
        z=''.join(P(p,'100b09','100b09',width) for p in paths)
        return '<g fill-rule="evenodd">'+G('translate(0 .79)',z.replace('100b09',shadow))+z+''.join(P(p,'@pressed' if pressed else '@letter') for p in paths)+'</g>'
    for i in [1,2,6,7]:cut(i,letters(menu+([accent] if i>2 else []),i in (2,7),'438100',1.91))
    return letters,route,ruta
DEFS_MENU=defs
defs=grad('tab','a75925 85431d 7a3918 723119 6e3119')+grad('letter','ffffff ffffff ffffff fffdf9 d2c9c4')+grad('pressed','ff9c15 ff7900 e55300')
signs[1]='M-4.2 3.2L-.45 -3.7L4.2 3Z'
LUZ={}
def paleta(pares):
    from collections import Counter,defaultdict
    M=defaultdict(Counter)
    for a,c in pares:
        x,y=split(b,d[int(a,16)])[1],split(b,d[int(c,16)])[1]
        for u,v in zip(x.reshape(-1,4),y.reshape(-1,4)):
            if u[3]>99: M['%02x%02x%02x'%tuple(u[:3])]['%02x%02x%02x'%tuple(v[:3])]+=1
    return {k:v.most_common(1)[0][0] for k,v in M.items()}
def cerca(c,m):
    v=lambda h:[int(h[i:i+2],16) for i in (0,2,4)]
    k=min(m,key=lambda q:sum(abs(x-y) for x,y in zip(v(q),v(c))))
    return m[k] if sum(abs(x-y) for x,y in zip(v(k),v(c)))<=30 else c
def enciende(z,m): return re.sub(r'#([0-9a-f]{6})',lambda k:'#'+cerca(k[1],m),z)

def sign(i,lit=True):
    p=signs[i]; f=['29f694','cdf629','ffd500','ff9400'][i] if lit else '004100'
    return G('translate(-.05 .1)',P(p,'310008','310008',1.5))+P(p,f)

def celda(i,ini=0,fin=None):
    P=D[J[i]['celda']]; todo=P; P=P[ini:fin]; x0=min(p[0] for p in todo); y0=min(p[1] for p in todo); j=J[i]; o=np.zeros((j['alto'],j['ancho'],4),np.uint8)
    for x,y,w,h,hf,vf,px,H in reversed(P):
        v=px; q=np.dstack([(v&31)*255//31,((v>>5)&31)*255//31,((v>>10)&31)*255//31,(v>=0)*255]).astype(np.uint8); q=q[:,::-1] if hf else q; q=q[::-1] if vf else q
        r=o[y-y0:y-y0+h,x-x0:x-x0+w]; m=q[...,3]>0; r[m]=q[m]
    ctx(o)
def pieza(key,D0=None):
    ds=split(b,d[int(key,16)])[1]; ctx(ds[:,::-1])
ID=lambda c:c
def tonos(m): return (lambda c:' '.join(cerca(x,m) for x in c.split())) if m else ID
NC=[0]
def dentro(forma,z):          # dibuja z recortado a la forma
    NC[0]+=1; return f'<clipPath id="q{NC[0]}"><path d="{forma}"/></clipPath><g clip-path="url(#q{NC[0]})">{z}</g>'
def lever():
    kn='M28 -8.6 Q31 -12.4 38 -13 C45 -13.2 47.2 -9.4 47.2 -2 L47.1 3.8 Q46.8 13.4 38 13.4 Q31.8 13.3 28 9.6Z'
    for i,(x,y,a) in enumerate([(10.85,20.45,-13),(11.55,17.4,-3.6),(11.55,16.3,0),(11.6,13.3,6.1)]):
        t=f'translate({x} {y}) rotate({a}) translate(-11.45 0)'+(' translate(0 -.75) scale(1 .945)' if i==0 else '')
        m=paleta([(p['hash'],r['hash']) for p,r in zip(J[11+i]['piezas'],J[17+i]['piezas'])])
        if i==3: kn='M28 -7 Q32.6 -10 38.6 -12.5 C45 -13.2 47.2 -9.4 47.2 -2 L47.1 3.8 Q46.8 13.4 38 13.2 Q32.6 12.2 28 8Z'
        for n,c in ((11+i,ID),(17+i,tonos(m))):
            celda(n,0,-1); ink=c('410000')
            z=G(t,dentro(kn,P(kn,c('7b2008'))+P('M35 -11.5Q41 -12.7 44.7 -9.2Q46.1 -7 46 -1Q45.7 5 42.3 6.7Q39.3 8 35 6.8Z',c('944a10'))
                +P('M41.7 -4.2Q43.4 -5 45 -3.6Q45.1 1.6 35 5.1V2.6Q41.7 1 41.7 -4.2Z',c('7b2008'))+P('M35 -5.8Q38.1 -5.2 38 -3.4Q37.8 -1.6 35 -1Z',c('7b2008'))
                +P('M36.9 -8.9Q37.8 -11.2 40.3 -11.3Q44 -11 45 -8.4V-5Q44.3 -3.9 42.5 -4.4Q41.3 -7 38.5 -7Q37 -7.4 36.9 -8.9Z',c('d58b08'))
                +P('M38.3 -8.8Q39 -10.7 40.6 -10.7Q43.6 -10.4 44.5 -8.2V-5.2Q44 -4.6 42.9 -4.9Q41.5 -7.7 38.9 -7.7Q38.2 -8 38.3 -8.8Z',c('e69c29'))
                +P('M27 -14H35.7V14H27Z',c('acde00'))+P('M27 3.4L35.7 5.6V14H27Z',c('73c500'))))+G(t,P(kn,'',ink,1))
            z+=G(t,P(RR(20.8,-13.2,8.9,26.9,1.6),c('7b2008'))+R(23.4,-8.6,3.9,17.6,1,c('a45a10')))+G(t,P(RR(20.8,-13.2,8.9,26.9,1.6),'',ink,1))
            z+=G(t,P(RR(-3,-12.1,26,24.7,.6),c('ffc500'))+R(-3,-12,26,1.9,0,c('ffe610'))+R(21.2,-12,1.7,22,0,c('ffe610'))+R(-3,11,25.8,1.4,0,c('d58b08')))+G(t,P(RR(-3,-12.1,26,24.7,.6),'',ink,1))
            z+=G(t,P(RR(3.5,-7.6,15.8,15.6,.3),c('620800')))
            z='<clipPath id="window"><path clip-rule="evenodd" d="M-10 -25H60V25H-10Z M5.65 -5.95H17.2V6H5.65Z"/></clipPath>'.replace('-5.95','-5.5' if i==3 else '-5.95').replace('d="M',f'transform="{t}" d="M')+'<g clip-path="url(#window)">'+z+'</g>'
            cut(n,z,end=-1)
            if n<17 or J[n]['piezas'][-1]['hash']!=J[11+i]['piezas'][-1]['hash']:
                celda(n,-1,None); s=G(t,P(RR(2,-8.5,19,17),c('620800')))+F(RR(5.9,-5.6,11.2,11.2,.2),c('733908 620800'),t,.35)+G(t+' translate(11.45 .2)',sign(i)); cut(n,s,start=-1)
def rail():
    ink='310008'; celda(10)
    z=P('M-3 13L23.3 9Q32.1 46 25.6 87L-3 82Z',ink)+P('M5.5 14Q9.6 48 5 83L24 86.4Q30 47 22 9.6Z','521800')+P('M7.1 34Q8.2 60 5 83L20 86Q21 80 21.6 74L11 77.6Q12 56 10.4 34Z','733908')
    rb='M22 9.6Q29.2 46 23.4 86L25.6 87Q31.6 46 24.1 9.6Z'; z+=P(rb,'ac5a00')+P(rb,'',ink,.8)+L('M20.8 12Q27.2 47 21.8 84','ac5a00',.9)
    for i,(x,y,a) in enumerate([(13.95,25.9,-8),(15.4,40.5,-4),(15.9,56,1),(14.7,70.15,7)]):
        t=f'translate({x} {y}) rotate({a})'; z+=G(t,P(RR(-6.4,-6.5,12.8,13.2,.3),'ac5a00')+R(-4.6,-4.7,9.6,9.8,0,'944a00')+R(-6.3,-6.4,1.5,13,0,'c56a00')+R(-6.3,5.2,12.6,1.4,0,'c56a00'))+G(t,P(RR(-6.4,-6.5,12.8,13.2,.3),'',ink,.75)+sign(i,False))
    for t in ('','translate(5 96) scale(1 -1)'):
        k='M-7 14L19.6 2.45Q21.1 1.8 22 3.2L25.9 11.6L-7 19Z'
        z+=G(t,dentro(k,P(k,'ac5a00')+(P('M-7 17.2L26 10.2V13L-7 21Z','944a00') if not t else P('M-7 12L21 1L22 4.4L-7 16.6Z','944a00'))+(P('M-7 13L19.6 1.6L22 2L22.4 4.2L-7 16.3Z','de8300') if not t else P('M-7 17L25.2 9.7L27 12L-7 20Z','de8300')))+P(k,'',ink,1))
    cut(10,z)
def cuerdas():
    pares={}
    for c in J[22:31]:
        for o,n in zip(D[c['celda']],D[c['celda'].replace(':19:6:',':19:10:')]):
            if o[7]!=n[7]: pares[f'{o[7]:016x}']=f'{n[7]:016x}'
    LUZ.update(paleta(pares.items()))
    def cada(k,w,h,f):
        key=next(p['hash'] for j in J for p in j['piezas'] if p['hash'].startswith(k))
        for kk,c in ((key,ID),(pares.get(key),tonos(LUZ))):
            if kk: pieza(kk); put(kk,draw(w,h,f(c)).transpose(0))
    SOGA='bd6a41 d58b41 de9c41 8b5231'
    tw='M-4.5 -5.6Q-3.7 -6.6 -2.5 -5.8L3.4 -1.9Q4.7 -.8 4.65 1L4.55 4.6Q3.8 6.2 2.6 5.2L-3.4 1.2Q-4.6 .2 -4.55 -1.4Z'
    def twist(t,c):
        return G(t,dentro(tw,P(tw,c('bd6a41'))+P('M-5 -3.4Q-3.6 -1.2 -1.4 .4L3.4 3.9L3 7L-5 2Z',c('8b5231'))+P('M-3 -5.2Q.4 -4.4 2.6 -1.6Q4 .6 3.3 3Q1.6 3.2 -.6 .9Q-2.9 -1.8 -3 -5.2Z',c('d58b41'))
            +P('M-1.8 -4Q.6 -3.2 2 -1Q3.1 .8 2.7 2.2Q1.4 2 -.1 .2Q-1.7 -1.8 -1.8 -4Z',c('de9c41')))+P(tw,'',c('623120'),.8))
    def cabo(k,t):
        def f(c):
            t2=t+' translate(.16 6.46)'; u=twist(t2,c)
            if k!='b870': u=f'<clipPath id="end"><path transform="{t}" d="M-8 -10H8V2H3.5L2.65 8H-8Z"/></clipPath><g clip-path="url(#end)">'+u+'</g>'
            else: u=F('M-3.8 -1Q-5.4 3 -2 5L2 6L4.1 2Z',c(SOGA),t)+u
            return u+twist(t,c)
        cada(k,16,16,f)
    cabo('d374','translate(7.5 9.2)'); cabo('b870','translate(7.2 10.1) rotate(-17)')
    kk='M2.1 .67Q.1 6 6 7.25Q10 8.6 12 4Q13 1 10.45 .38Q5 -.45 2.1 .67Z'
    cada('1fc8',16,8,lambda c:F(kk,c(SOGA),'',.3,.8)+P(kk,'',c('623120'),.8))
    man='M-4.22 4H4.22C3.9 9.8 6.8 9.5 6.1 17.9Q6.1 22 4.3 24.7L4 28H-4L-4.3 24.7Q-6.1 22 -6.1 17.9C-6.8 9.5 -3.9 9.8 -4.22 4Z'
    an='M-5.3 -2.6Q0 -3 5.3 -2.6Q5.8 -1.5 5.4 2.3Q3.75 3.2 -5.3 2.55Q-5.8 0 -5.3 -2.6Z'
    def mango(t,c):
        z=F('M-4.02 3.6L-3.69 1.17Q-.06 .27 3.25 1.11L3.98 3.6Z',c(SOGA),t)
        z+=G(t,dentro(man,P(man,c('8b1800'))+P('M-7 12.6Q-2.6 11.4 -.4 14.4Q1.3 17.4 .7 28H-7Z',c('621810'))+P('M-7 21Q-1 24.6 7 21.6V29H-7Z',c('411008'))
            +P('M.6 6Q3.4 5.8 3.7 9.6Q4 13.6 2.6 14.2Q1.2 14 .8 10.6Z',c('d5524a'))))+G(t,P(man,'',c('291818'),.95))
        for y in (4.95,27.8):
            u=t+f' translate(0 {y})'; z+=G(u,P(an,c('8b7b6a'))+P('M-5.3 -2.6L-3.1 -2.75L-3.1 2.68L-5.3 2.55Q-5.8 0 -5.3 -2.6Z',c('6a4139'))+P('M1.5 -2.78L4.1 -2.66L4.1 2.5L1.5 2.76Z',c('d5bdac'))+P('M-3 1.5Q0 2.1 5.4 1.3L5.3 2.4Q2 3.1 -3 2.7Z',c('524a41'),'',1,.45))+G(u,P(an,'',c('291818'),.85))
        return z
    for i,x,y,a in [(22,8,.1,0),(23,8,.35,-3.6),(24,7.8,.35,-8.4),(26,7.13,.25,5.9),(27,7.13,.18,8.5),(29,10.87,-1.95,-26)]:
        t=f'translate({x} {y+16}) rotate({a}) translate(0 -16)'
        if i==29:
            j=J[i]; D2=D[j['celda'].replace(':19:6:',':19:10:')]; t='translate(40 51) '+t+' translate(0 .86) scale(.96 .93)'
            for P2,c in ((D[j['celda']],ID),(D2,tonos(LUZ))):
                J.append(dict(celda='tmp',ancho=j['ancho'],alto=j['alto'])); D['tmp']=P2; celda(len(J)-1); J.pop(); im=draw(j['ancho'],j['alto'],mango(t,c))
                for p,r in list(zip(j['piezas'],P2))[:4]:
                    q=crop(im,*[p[n]for n in ('x','y','w','h')]); q=q.transpose(0) if p['hf'] else q; q=q.transpose(1) if p['vf'] else q; put(f'{r[7]:016x}',q)
        else:
            p=next(p for p in J[i]['piezas'] if p['h']==32); cada(p['hash'],16,32,lambda c:mango(t+(' scale(.947 1)' if i in (26,27) else ''),c))
    bo='M-3 1.2Q-3.8 3.6 -6.2 5.5Q-6.3 7.4 -4.5 7.5Q-3.9 9 -2 8.6Q-.9 8.2 -.5 7Q-.2 9.6 1.6 9.6Q3 9.6 3.3 8.3Q5.2 9 5.7 7.4Q6.9 6.7 5.9 5.5Q3.4 3.2 3 1.2Z'; at='M-3.5 .32Q0 -.6 3.5 .35L3.3 2.5Q-.2 3.2 -3.45 2.4Z'
    for k,x,y,a in [('8569',7.23,-.01,-7),('523b',6.2,1.95,-20),('76be',9.15,1.45,18),('92e8',5.3,4.05,-41)]:
        t=f'translate({x} {y}) rotate({a})'; cada(k,16,16,lambda c:F(bo,c(SOGA),t,.3,.7)+G(t,P(bo,'',c('623120'),.8))+F(at,c('8b1800 621810'),t,.3,.4)+G(t,P(at,'',c('411008'),.65)))
MAR='004152 004a6a 003139 005262 00415a 005a73 006283 00625a'
def switch():
    dk='001018'; celda(15)
    u=P('M2 25Q4 14 15 11L17 14Q8 16 6.5 25Z M1 22H14V25H1Z M4 15L6.5 13L16 22V25H14Z M10.82 11L11.42 10.02L16 14V16Z','002929')
    k='M16.7 25L14.2 9.4Q13.5 6.4 16.8 5.4Q28.5 1.7 44 .7H52Q67.5 1.7 79.2 5.4Q82.5 6.4 81.8 9.4L79.3 25Z'
    onda=lambda y,h,c:''.join(G(e,P(f'M48.1 {y}Q43 {y-.7} 38.6 {y+.5}T28 {y+.9}T15 {y+2.2}V{y+2.2+h*.5}Q22 {y+h+1.6} 28 {y+h+.7}T39 {y+h*.8+.2}T48.1 {y+h}Z',c)) for e in ('','translate(96 0) scale(-1 1)'))
    u+=dentro(k,P(k,'004152')+onda(5.6,1.5,'004a6a')+onda(10,1.7,'004a6a')+onda(14.4,1.3,'004a6a')+onda(18.3,1.8,'004a6a')+onda(22.4,1.2,'004a6a')+P(k,'','005a73',3.6))+P(k,'',dk,1)
    pl='M18.5 7.35Q27.2 4.2 35.6 3.7L36.55 19.92L22.1 22.6Z'; u+=P(pl,'00a483')+P(pl,'','002929',1)
    f='M20.9 14.33L27.95 6.45L28.15 10.4Q31 9.1 34.02 9.14L34.25 15.27L29.3 15.4L29.74 19.73Z'
    u+=P(f,'004152')+P('M20.9 14.33L27.95 6.45L28.15 10.4Q31 9.1 34.02 9.14L34.1 11.2Q30.4 11.1 26.8 12.7L26.5 10.6L22.4 15.2Z','001018')+P(f,'','002929',.8)
    cut(15,u,3,4);cut(15,u,5,7)
    put('4af91',crop(draw(96,24,u),44,0,8,16))
    for n in (16,21):
        m=paleta([(p['hash'],r['hash']) for p,r in zip(J[16]['piezas'],J[21]['piezas'])]) if n==21 else None; c=tonos(m); celda(n); ng=c('000000')
        k='M8.3 26Q6 21 1 11Q-1 5 10 2Q24 -2 24.44 7.55L24.48 24Z'
        h=dentro(k,P(k,c('9c5a18'))+P('M13 1Q18.2 4.4 19.4 9Q20.2 13 20 19H26V-1Z',c('944a10'))+P('M5 11.4Q7.2 10.6 7.6 14.4L8 20L5 21L2 13Z',c('944a10'))
            +P('M7.6 19Q6 4.4 11 3.9Q16.4 3.6 18.2 8.6Q19.7 12.8 19.7 18Z',c('c58b39'))+P('M7 8.5Q12.2 7.6 14.8 11.2Q16.8 14.2 17 19H7.6Z',c('bd7318'))+P('M8.4 19Q7.6 12.2 10.8 12Q13.8 12.2 14.2 19Z',c('c58b39'))
            +P('M3 19.8L26 15.7V25L8 27.4Z',c('00625a'))+P('M9.2 18.7L19.4 16.9L19.5 26H11.2Z',c('08a48b'))+P('M9.2 18.7L19.4 16.9V17.9L9.5 19.7Z',c('10836a')))+P(k,'',ng,1.1)
        r='translate(16 26) rotate(-8)'; an=RR(-9.6,-2.5,19.2,5.4,1.5); h+=G(r,P(an,c('10836a'))+P('M-5.8 -2H5.9V2.4H-5.8Z',c('bdbdb4'))+P('M-8.6 -2.4H7.6V-1.2H-8.6Z',c('c58b39')))+G(r,P(an,'',ng,1))
        k='M9.2 58L4.1 34.4Q3.2 31 8.32 30.2L26.1 27.6Q31.5 27 31.52 31.99V58Z'
        h+=P(k,c('733100'))+P('M4 33.4Q4.4 30.4 8.32 29.8L26.31 27.1Q30.8 26.6 31.4 30L6 33.6Z',c('944a10'))+P(k,'',ng,1.1)
        h+=P('M7.46 34.3L27.4 30.9L28.17 49.84L11.68 52.51Z',c('eebd00'))+P('M11.25 50.6L28.1 47.9L28.17 49.84L11.68 52.51Z',c('cdac10'))+P('M9.8 36.2L25.6 33.4L26.2 47.9L13.2 50Z',c('00625a'),ng,.7)
        h+=P('M9.8 36.2L25.6 33.4L25.7 34.9L11.3 37.4L14.2 49.8L13.2 50Z',ng)
        f='M12.15 42.24L17.39 35.96L17.72 39.1L23.91 38.56L24.18 44.77L18.66 45.09L18.9 48.15Z'
        h+=G('translate(-.4 -.7)',P(f,c('6a3100'),c('6a3100'),.6))+P(f,c('ff7b00')); cut(n,h)
def ruta():
    letters,route,rt=LETRAS
    for i in [3,4,8,9]:cut(i,G('translate(5 8)',letters(route if i<8 else rt,i in (4,9),'633009',1.8 if i>=8 else 1.6)),end=2)
    u=P('M-3 2.47H24Q31.5 2.47 31.5 10V26H-3Z','@tab','190e08',1.1)
    u+=L('M-1 3.57H24Q30.45 3.57 30.45 10V26','f78b14',1.14)+L('M25.4 3.67Q29.39 4.05 30.21 8.09','ffd841',1.14)+L('M26.77 4Q28.19 4.22 29.15 5.83','fffbcb',1.29)
    u+=O(14.86,14.68,12.4,9.7,'ff8610')
    celda(3)
    baja='Q23.9 4.9 20.6 5.7L16.4 7.2L20 7.3Q19 10.6 15.6 11.5Q12.8 12.5 10 12.2'
    k='M1.5 20Q2.4 13.6 5.6 9Q9.6 3.7 15 1.7Q24.4 -.9 24.3 2'+baja+'Q7.6 11.8 5.4 13.9Q3.5 16.2 1.5 20Z'
    v='M9.2 11.4Q8.8 8.4 12 5.2Q15.4 2 19 1.1Q24.4 .2 24.3 2'+baja+'Z'
    u+=dentro(k,P(k,'7b4a29')+P('M9 6.4L10 13L1 21L3 15Z','ac4a10'))+P(k,'','000000',1.3)+dentro(v,P(v,'ffffff')+P('M8 12Q8.6 7.6 12.4 4.2Q15.6 1.4 19 .4L19.4 1.3Q15.6 2.6 12.9 5.2Q9.9 8.2 9.9 12.6Z','acacac')
        +P('M24.6 2.6Q22.6 4.2 19.6 4.7Q15.8 5.5 13.6 8L15.8 8.6L25 6Z','dedede')+P('M24.6 3.7Q22.4 4.9 19.8 5.3L15 8Z','acacac')+P('M20 7.4Q17.6 9.8 14.6 10.6Q12 11.4 9.8 11.3V13.4L20 12Z','acacac'))+P(k,'','000000',.9)
    cut(3,u,start=2)
def pinta(celdas,pak):
    global D,J,b,d,LETRAS,defs
    D=dict(celdas); b,d=pak; J=[describe(n) for n in CELDAS]; relleno.dib=draw; propias=defs; defs=DEFS_MENU; LETRAS=menu(); defs=propias
    for f in (lever,rail,switch,cuerdas,ruta): f()
    return PIEZAS
