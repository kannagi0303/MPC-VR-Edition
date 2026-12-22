// SPDX-License-Identifier: GPL-3.0-or-later
// The motion and gold rules are rendered separately by StartupMark.hlsl.
using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
using System.IO;

public static class EditionTitle
{
    const int Width=1280, Height=400;
    static void Line(Graphics g, string text, float cap, float y, float width, FontFamily font)
    {
        float sum=0;
        var paths=new GraphicsPath[text.Length];
        for (int j=0;j<text.Length;j++) {
            var p=paths[j]=new GraphicsPath();
            p.AddString(text[j].ToString(),font,0,cap*1.45f,PointF.Empty,StringFormat.GenericTypographic);
            sum+=text[j]==' ' ? cap*.46f : p.GetBounds().Width;
        }
        float spacing=(width-sum)/(text.Length-1);
        float x=(Width-sum-(text.Length-1)*spacing)/2;
        for (int j=0;j<text.Length;j++) {
            using (var p=paths[j]) {
                var box=p.GetBounds();
                if (text[j]!=' ') {
                    g.ResetTransform();
                    g.TranslateTransform(x-box.X,y-box.Y);
                    g.FillPath(Brushes.White,p);
                }
                x+=(text[j]==' ' ? cap*.46f : box.Width)+spacing;
            }
        }
        g.ResetTransform();
    }

    public static void Bake(string path)
    {
        using (var logo=new Bitmap(Width,Height))
        using (var g=Graphics.FromImage(logo))
        using (var font=new FontFamily("Baskerville Old Face")) {
            g.Clear(Color.Transparent);
            g.SmoothingMode=SmoothingMode.AntiAlias;
            Line(g,"MEDIA PLAYER CLASSIC",37,67,842,font);
            Line(g,"VIDEO RENDERER",83,143,1110,font);
            Line(g,"EDITION",48,284,445,font);
            g.Flush();
            EditionArtwork.WriteCoverage(logo,path);
        }
    }
}
