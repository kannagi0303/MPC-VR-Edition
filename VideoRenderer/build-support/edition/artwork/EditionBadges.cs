// SPDX-License-Identifier: GPL-3.0-or-later
// Authoring only. No font installation or generation step needed for playback.
using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
using System.IO;

public static class EditionBadges
{
    // Row order matches BadgeKind. Each 192px row has three independently
    // animated coverage layers and a wordmark. Keep 16px of filtering gutter.
    const int Width = 1024, Height = 2816, Cell = 192;
    static readonly string[] Titles = {
        "DLSS SR", "DLAA", "RTX VSR", "DLSS MFG", "OPTICAL FLOW",
        "ADAPTIVE", "MEMORY", "COLOR", "SKIN", "VR"
    };
    static readonly string[] Captions = {
        "", "", "", "", "", "TONE", "COLOR", "ENHANCEMENT", "TONE", "PROJECTION"
    };
    static readonly int[] TitleWidths = {293,188,302,345,376,333,313,232,153,95};
    static readonly int[] CaptionWidths = {0,0,0,0,0,158,194,363,158,329};

    static void Word(Graphics g, string s, float x, float y, float w, float h, bool bold, float space)
    {
        using (var font = new FontFamily("Segoe UI"))
        using (var line = new GraphicsPath()) {
            float left = 0;
            foreach (char ch in s) {
                if (ch == ' ') { left += 32 + space; continue; }
                using (var glyph = new GraphicsPath()) {
                    glyph.AddString(ch.ToString(), font, bold ? 1 : 0, 100, PointF.Empty, StringFormat.GenericTypographic);
                    var box = glyph.GetBounds();
                    using (var tr = new Matrix(1,0,0,1,left-box.X,0)) glyph.Transform(tr);
                    line.AddPath(glyph, false);
                    left += box.Width + space;
                }
            }
            var r = line.GetBounds();
            using (var m = new Matrix(w/r.Width,0,0,h/r.Height,x-r.X*w/r.Width,y-r.Y*h/r.Height)) line.Transform(m);
            g.FillPath(Brushes.White,line);
        }
    }

    static void Layer(Graphics g, int row, int layer)
    {
        g.ResetTransform();
        g.TranslateTransform(layer*Cell+22,row*Cell+25);
    }

    static void Icon(Graphics g, int row)
    {
        using (var p = new Pen(Color.White,10)) {
            Layer(g,row,0);
            if (row < 3) {
                g.DrawLines(p,new Point[]{new Point(0,42),new Point(0,135),new Point(96,135)});
                g.DrawLines(p,new Point[]{new Point(52,5),new Point(130,5),new Point(130,80)});
                Layer(g,row,1);
                for (int j=0;j<3;j++) for (int i=0;i<3;i++) {
                    if (i+j>=4) continue;
                    int size=25-(i+j)*3;
                    using (var b=new SolidBrush(Color.FromArgb(248-(i+j)*40,Color.White)))
                        g.FillRectangle(b,18+32*i,117-32*j-size,size,size);
                }
                Layer(g,row,2);
                using (var star=new GraphicsPath()) {
                    star.AddBezier(97,8,97,32,103,38,127,38);
                    star.AddBezier(127,38,103,38,97,44,97,68);
                    star.AddBezier(97,68,97,44,91,38,67,38);
                    star.AddBezier(67,38,91,38,97,32,97,8);
                    g.FillPath(Brushes.White,star);
                }
            } else if (row==3) {
                for (int i=0;i<3;i++) {
                    Layer(g,row,i);
                    int x=5+i*29,y=35-i*15;
                    var r=new Point[]{new Point(x+22,y),new Point(x+92,y),new Point(x+70,y+101),new Point(x,y+101)};
                    if (i==2) g.DrawPolygon(p,r);
                    else g.DrawLines(p,new Point[]{new Point(x+36,y),r[0],r[3],new Point(x+14,y+101)});
                }
            } else if (row==4) {
                p.StartCap=p.EndCap=LineCap.Round;
                for(int i=0;i<3;i++) {
                    Layer(g,row,i);
                    int y=50+39*i;
                    g.DrawBezier(p,3,y,59,y+29,85,y-68,144,y-35);
                    g.FillEllipse(Brushes.White,124-i*42,y-52+i*16,20,20);
                }
            } else if (row==5) {
                g.FillPie(Brushes.White,14,22,122,122,180,180);
                Layer(g,row,1);
                g.DrawLine(p,0,84,150,84);
                Layer(g,row,2);
                p.Width=8;
                for(int i=0;i<3;i++) g.DrawLine(p,18+i*14,102+i*17,132-i*14,102+i*17);
            } else if(row==6) {
                for (int i=0;i<3;i++) {
                    Layer(g,row,i);
                    double theta=(i*120-90)*Math.PI/180;
                    g.DrawEllipse(p,33+(float)Math.Cos(theta)*33,38+(float)Math.Sin(theta)*33,80,80);
                }
            } else if(row==7) {
                for(int i=0;i<3;i++) {
                    Layer(g,row,i);
                    int x=4+47*i;
                    g.DrawPolygon(p,new Point[]{new Point(x,125),new Point(x+38,16),new Point(x+50,16),new Point(x+12,125)});
                }
            } else if(row==8) {
                for(int i=0;i<3;i++) {
                    Layer(g,row,i);
                    int r=64-20*i;
                    g.DrawArc(p,74-r,70-r,2*r,2*r,-65+40*i,287);
                }
            } else {
                g.DrawArc(p,8,4,132,132,0,360);
                Layer(g,row,1);
                g.DrawEllipse(p,44,4,60,132);
                Layer(g,row,2);
                g.DrawEllipse(p,8,43,132,54);
            }
        }
    }

    // One shared waveform, eight pairs of labels in wire order. The original
    // VR atlas and numeric cells stay at their existing coordinates.
    static void Audio(Graphics g)
    {
        using (var p=new Pen(Color.White,14)) {
            p.StartCap=p.EndCap=LineCap.Round;
            int[] halfLengths={61,32,13};
            for(int layer=0;layer<3;layer++) {
                g.ResetTransform();
                g.TranslateTransform(96+layer*Cell,2048+96);
                for(int i=-layer;i<=layer;i+=Math.Max(1,2*layer)) {
                    int h=halfLengths[layer];
                    g.DrawLine(p,i*29,-h,i*29,h);
                }
            }
        }
        g.ResetTransform();
        string[] titles={"STEREO","STEREO","5.1 \u2192 2.0","7.1 \u2192 2.0","BINAURAL","AUDIO","STEREO","MULTICHANNEL"};
        string[] values={"NATURAL","SURROUND","SURROUND","SURROUND","SPEAKERS","ENHANCEMENT","DOWNMIX","SURROUND"};
        int[] widths={177,177,200,200,228,151,177,350};
        int[] captions={188,240,240,240,222,274,215,240};
        for(int i=0;i<8;i++) {
            int x=i<4 ? 600 : 48;
            int y=(i<4 ? 2048 : 2240)+144*(i%4);
            Word(g,titles[i],x,y+18,widths[i],42,true,4);
            Word(g,values[i],x,y+88,captions[i],36,true,5);
        }
    }

    public static void Bake(string path)
    {
        using (var atlas=new Bitmap(Width,Height))
        using (var g=Graphics.FromImage(atlas)) {
            g.SmoothingMode=SmoothingMode.AntiAlias;
            for (int i=0;i<Titles.Length;i++) {
                Icon(g,i);
                g.ResetTransform();
                Word(g,Titles[i],600,Cell*i+33,TitleWidths[i],56,true,4);
                if (Captions[i].Length>0)
                    Word(g,Captions[i],600,Cell*i+113,CaptionWidths[i],48,true,5);
            }
            // Caption alphabet and fixed parts of dynamic labels.
            string glyphs="0123456789pK";
            for (int i=0;i<glyphs.Length;i++) {
                float w=i==1 ? 15 : 24;
                Word(g,glyphs[i].ToString(),i*48+24-w/2,i==10?1946:1937,w,i==10?34:36,true,0);
            }
            Word(g,"FPS",600,1937,85,36,true,4);
            Word(g,"TARGET",702,1942,173,29,true,6);
            using(var p=new Pen(Color.White,4)) {
                g.DrawLine(p,916,1955,970,1955);
                g.DrawLines(p,new Point[]{new Point(956,1941),new Point(971,1955),new Point(956,1969)});
            }
            Audio(g);
            g.Flush();
            EditionArtwork.WriteCoverage(atlas,path);
        }
    }
}

public static class EditionArtwork
{
    // Shared R8 stream decoded by CDX11VideoProcessor::CreateMark.
    public static void WriteCoverage(Bitmap atlas,string path)
    {
        int Width=atlas.Width, Height=atlas.Height;
        int[] pixels=new int[Width*Height];
        var data=atlas.LockBits(new Rectangle(0,0,Width,Height),ImageLockMode.ReadOnly,PixelFormat.Format32bppArgb);
        Marshal.Copy(data.Scan0,pixels,0,pixels.Length);
        atlas.UnlockBits(data);
        using(var output=new BinaryWriter(File.Create(path))) {
            for (int i=0;i<pixels.Length;) {
                byte a=(byte)(pixels[i]>>24);
                int j=i+1;
                while(j<pixels.Length && j-i<255 && (byte)(pixels[j]>>24)==a) j++;
                output.Write((byte)(j-i));
                output.Write(a);
                i=j;
            }
        }
    }
}
