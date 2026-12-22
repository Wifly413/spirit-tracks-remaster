// Compile the painted material swatches into the port's hash-addressed texture
// format. The existing pack supplies masks, palette and texture coordinates.
// All work happens before launch, so the GPU still receives one texture.
using System;
using System.IO;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
using V = System.Numerics.Vector3;
using static System.Math;

public static class TerrainPack {
    sealed class Tile {
        public readonly int W, H;
        public readonly byte[] Pixels;
        public readonly V Mean;
        public Tile(string path) {
            using var b = new Bitmap(path);
            W = b.Width; H = b.Height;
            Pixels = new byte[W*H*4];
            Transfer(b, false);
            long r=0, g=0, blue=0;
            for (int i=0; i<Pixels.Length; i+=4) {
                r+=Pixels[i+2]; g+=Pixels[i+1]; blue+=Pixels[i];
            }
            Mean = new V(r,g,blue)/(W*H);
        }
        public Tile(int w, int h) { W=w; H=h; Pixels=new byte[W*H*4]; }
        void Transfer(Bitmap b, bool write) {
            var bits = b.LockBits(new Rectangle(0,0,W,H),
                write ? ImageLockMode.WriteOnly : ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
            try {
                for (int y=0; y<H; y++) {
                    var p = IntPtr.Add(bits.Scan0, y*bits.Stride);
                    if (write) Marshal.Copy(Pixels,y*W*4,p,W*4);
                    else Marshal.Copy(p,Pixels,y*W*4,W*4);
                }
            } finally { b.UnlockBits(bits); }
        }
        public void Save(string path) {
            using var b = new Bitmap(W,H,PixelFormat.Format32bppArgb);
            Transfer(b,true);
            b.Save(path,ImageFormat.Png);
        }
        public V Get(int x,int y) {
            int i=4*(y*W+x);
            return new V(Pixels[i+2],Pixels[i+1],Pixels[i]);
        }
        public void Put(int x,int y,V c,byte a) {
            int i=4*(y*W+x);
            Pixels[i]=Byte(c.Z); Pixels[i+1]=Byte(c.Y); Pixels[i+2]=Byte(c.X); Pixels[i+3]=a;
        }
        public V Sample(float u,float v) {
            float x=Clamp(u*W-.5f,0,W-1), y=Clamp(v*H-.5f,0,H-1);
            int i=(int)x, j=(int)y, k=Min(i+1,W-1), l=Min(j+1,H-1);
            return V.Lerp(V.Lerp(Get(i,j), Get(k,j), x-i),V.Lerp(Get(i,l),Get(k,l),x-i),y-j);
        }
        // Subpixel taps keep fine strokes stable in the mip chain.
        public V Footprint(float u,float v,int w,int h) {
            float dx=.25f/w, dy=.25f/h;
            return (Sample(u-dx,v-dy)+Sample(u+dx,v-dy)+Sample(u-dx,v+dy)+Sample(u+dx,v+dy))*.25f;
        }
        // Converge smoothly to the same edge on opposite sides of a repeat.
        // Leave non-repeated axes and the original alpha channel untouched.
        public void Stitch(bool vertical,int band) {
            int len=vertical?H:W, count=vertical?W:H;
            for(int i=0;i<band;i++) for(int j=0;j<count;j++) {
                int x=vertical?j:i, y=vertical?i:j, xx=vertical?j:len-1-i, yy=vertical?len-1-i:j;
                V a=Get(x,y), b=Get(xx,yy);
                float t=.5f*(1-Smooth(0,band,i));
                Put(x,y,V.Lerp(a,b,t),Pixels[(y*W+x)*4+3]);
                Put(xx,yy,V.Lerp(b,a,t),Pixels[(yy*W+xx)*4+3]);
            }
        }
    }
    static byte Byte(float f) => (byte)Clamp((int)(f+.5f),0,255);
    static float Smooth(float a,float b,float v) {
        float t=Clamp((v-a)/(b-a),0,1);
        return t*t*(3-2*t);
    }

    public static void Build(string root,string art,string output) {
        var meadow = new Tile(Path.Combine(art,"prado.png"));
        meadow.Stitch(false,meadow.W/32);
        meadow.Stitch(true,meadow.H/32);
        var stone = new Tile(Path.Combine(art,"talud.png"));
        var trail = new Tile(Path.Combine(art,"bosque.png"));
        trail.Stitch(false,trail.W/32);
        void Bake(string hash,string kind,int width,bool repeatX,bool repeatY) {
            // The moving train's rails have a separate gauge and silhouette.
            // Only the station's rails existed in the first texture pack.
            bool trainRail=kind=="via-tren";
            var src = new Tile(trainRail ? Path.Combine(art,"via-tren-ds.png") : Path.Combine(root,hash+".png"));
            int height = width*src.H/src.W;
            var dst = new Tile(width,height);
            bool grass=kind=="prado" || kind=="borde" || kind=="campo" || kind=="tierra" || kind=="playa";
            var mat = grass ? meadow : kind.StartsWith("talud") ? stone : new Tile(Path.Combine(art,trainRail?"vias.png":kind+".png"));
            for(int y=0;y<height;y++) for(int x=0;x<width;x++) {
                float u=(x+.5f)/width, v=(y+.5f)/height;
                V basis=src.Sample(u,v);
                float s=u,t=v;
                if(kind=="vias") t=Clamp(t,.093f,.92f); // trim the swatch's letterbox, use the actual rail alpha
                if(trainRail) t=Clamp(.5f+(v-.5f)*1.21f,.093f,.92f);
                if(kind=="muro") t=v*.82f; // six complete courses, no half row
                if(kind=="talud2") s=1-s;
                V paint=mat.Footprint(s,t,width,height);
                V result;
                if(grass) {
                    // Mask only greens, so paths and soil keep their silhouettes.
                    // The DS uses the same patch rotated against several different edges.
                    float coverage=Smooth(4,32,basis.Y-basis.X);
                    float edge=Min(Min(u,1-u), Min(v,1-v));
                    bool train=kind=="campo" || kind=="tierra" || kind=="playa";
                    // The meadow itself repeats, so the plain patch keeps its blades up to the edge
                    // (fading them there drew a faint grid over the village).
                    float fade=kind=="prado"?1:Smooth(0,train?.009f:.024f,edge);
                    V detail=paint-mat.Mean;
                    if(train) {
                        // Break up the long parallel bands when looking down the track.
                        V cross=mat.Footprint((2*v+.13f)%1,(2*u+.41f)%1,width/2,height/2)-mat.Mean;
                        result=basis+coverage*fade*(detail*.78f+cross*.36f+new V(-7,-3,10));
                    } else {
                        V under=V.Lerp(basis,new V(179,219,78),.54f*Smooth(138,208,basis.Y));
                        result=V.Lerp(basis,under+detail*.85f+new V(-8,-3,1),coverage*fade);
                    }
                } else if (kind=="muro") {
                    // The station mesh stretches its brickwork across the wall.
                    result=src.Mean+1.23f*(paint-mat.Mean)+.34f*(basis-src.Mean);
                } else if (kind=="vias" || trainRail) {
                    result=paint; // true coverage is stored separately in the pack
                    if(trainRail && (v<.18f || v>.82f)) {
                        // Ballast either side of the tracks, clear of the actual rails.
                        V sand=trail.Sample(u,.70f+Min(v,1-v)*1.5f)-new V(169,109,47);
                        result+=sand*(1-Smooth(.09f,.18f,Min(v,1-v)));
                    }
                } else if(kind.StartsWith("talud")) {
                    // Different UV breaks on the front and corner pieces.
                    // Keep the original shade near the top and the foot of the cliff.
                    float weight=.84f*Smooth(0,.10f,v)*Smooth(0,.10f,1-v);
                    result=V.Lerp(basis,paint+(src.Mean-mat.Mean)*.78f,weight);
                } else {
                    float balance=kind=="anden"?.92f:kind=="tejas"?.45f:.80f;
                    result=paint+(src.Mean-mat.Mean)*balance;
                }
                int i=(y*src.H/height*src.W+x*src.W/width)*4;
                dst.Put(x,y,result,src.Pixels[i+3]);
            }
            if(repeatX) dst.Stitch(false,width/32);
            if(repeatY) dst.Stitch(true,height/32);
            dst.Save(Path.Combine(output,hash+".png"));
        }
        // Shared grass, slope transitions, and sandstone at the first village.
        Bake("cde56b1bd1b0e686","prado",512,true,true);
        Bake("573190ff8a3d977a","borde",512,false,false);
        Bake("442bc6b1b6bae489","borde",512,false,false);
        Bake("68496d4bad5a879d","borde",512,false,false);
        Bake("aa3a256fa8a6f008","borde",512,false,false);
        Bake("4142edf77b25e873","talud",512,true,false);
        Bake("602161c7258a95ef","talud2",512,true,false);
        // Train land, dirt, coast.
        Bake("9f6318eee0ab870f","campo",1024,true,true);
        Bake("a3f63db9cf8d5b79","tierra",1024,false,false);
        Bake("eaa9173e33b45584","playa",1024,false,false);
        // Station and timber decking.
        Bake("0bc4804c794dcd13","anden",512,true,true);
        Bake("4d261a9459513e8a","ladrillos",256,true,true);
        Bake("5446d1c5a6a9b99c","tejas",512,true,false);
        Bake("459cbe515704f7ca","muro",512,true,true);
        Bake("a73ab235b4b648dc","vias",512,true,false);
        Bake("70fd1d0a0e140df2","via-tren",512,true,false);
        Bake("980077bd3347da45","madera",1024,true,true);

        // The forest floor shares an atlas with two tree rows. Preserve both
        // rows byte-for-byte, including the alpha cut-outs and UV padding.
        const string forest="86308e3aa0f8249e.png";
        var atlas=new Tile(Path.Combine(root,forest));
        if(atlas.W!=512 || atlas.H!=1024) throw new InvalidDataException(forest);
        for(int y=768;y<1024;y++) for(int x=0;x<512;x++) {
            float v=(y-768+.5f)/256;
            V paint=trail.Footprint((x+.5f)/512,v*.79f,512,256);
            V color=V.Lerp(atlas.Get(x,y),paint-new V(14,3,14),.88f*Smooth(0,.04f,v));
            atlas.Put(x,y,color,atlas.Pixels[4*(y*512+x)+3]);
        }
        atlas.Save(Path.Combine(output,forest));
    }
}
