# Builds src\owlshot.ico from the brand logo (owl on a dark squircle badge on black).
# Keys out ALL dark background (badge, border, outer black and the aperture gaps that reach it) to
# 100% transparency with anti-aliased edges; only the coral owl + white eyes (and their enclosed pupils)
# remain. The figure is cropped to fill ~90% of the canvas, then written as supersampled PNG frames
# 16..256 (light unsharp mask on the small ones).
# Usage: powershell -ExecutionPolicy Bypass -File tools\make_icon.ps1 [-Src logo.jpg] [-Out src\owlshot.ico]
param(
    [string]$Src = "$env:USERPROFILE\Desktop\owlshot_logo.jpeg",
    [string]$Out = "$PSScriptRoot\..\src\owlshot.ico",
    [double]$Fill = 0.90
)
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.IO;
using System.Drawing;
using System.Drawing.Imaging;
using System.Drawing.Drawing2D;
using System.Collections.Generic;
using System.Runtime.InteropServices;

public static class OwlIco {
    const int DarkMax = 70;    // max(R,G,B) at or below this = background candidate
    const float Lo = 48f, Hi = 200f;   // soft-key ramp on max(R,G,B) for edge pixels
    const int EdgeZone = 3;    // px around the background where alpha is keyed softly

    static int[] Read(Bitmap b) {
        var d = b.LockBits(new Rectangle(0, 0, b.Width, b.Height), ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
        var px = new int[b.Width * b.Height];
        Marshal.Copy(d.Scan0, px, 0, px.Length);
        b.UnlockBits(d);
        return px;
    }

    static Bitmap Master(string src, float fill) {
        int w, h; int[] px;
        using (var b = new Bitmap(src)) { w = b.Width; h = b.Height; px = Read(b); }
        int n = w * h;
        var mx = new byte[n];
        for (int i = 0; i < n; i++) {
            int c = px[i];
            mx[i] = (byte)Math.Max((c >> 16) & 255, Math.Max((c >> 8) & 255, c & 255));
        }

        // Background = dark pixels connected to the image border (flood fill). Enclosed dark parts (pupils) stay.
        var bg = new bool[n];
        var stack = new Stack<int>();
        for (int x = 0; x < w; x++) { stack.Push(x); stack.Push((h - 1) * w + x); }
        for (int y = 0; y < h; y++) { stack.Push(y * w); stack.Push(y * w + w - 1); }
        while (stack.Count > 0) {
            int i = stack.Pop();
            if (bg[i] || mx[i] > DarkMax) continue;
            bg[i] = true;
            int x = i % w, y = i / w;
            if (x > 0) stack.Push(i - 1);
            if (x < w - 1) stack.Push(i + 1);
            if (y > 0) stack.Push(i - w);
            if (y < h - 1) stack.Push(i + w);
        }

        // Distance (chessboard, capped) to background, for the soft-key edge zone.
        var near = new bool[n];
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                if (!bg[y * w + x]) continue;
                for (int dy = -EdgeZone; dy <= EdgeZone; dy++) {
                    int yy = y + dy; if (yy < 0 || yy >= h) continue;
                    for (int dx = -EdgeZone; dx <= EdgeZone; dx++) {
                        int xx = x + dx; if (xx < 0 || xx >= w) continue;
                        near[yy * w + xx] = true;
                    }
                }
            }

        // Eyes: the pupils touch the dark outline, so the flood fill reaches them. Fit a circle to each eye's
        // white (bbox width = diameter, bottom = circle bottom; the brow cuts the top) and keep it opaque.
        var eyes = new float[2, 3];
        for (int e = 0; e < 2; e++) {
            int x0 = e == 0 ? 0 : w / 2, x1 = e == 0 ? w / 2 : w, l = w, r = -1, bot = -1;
            for (int y = 0; y < h; y++)
                for (int x = x0; x < x1; x++) {
                    int c = px[y * w + x];
                    if (Math.Min((c >> 16) & 255, Math.Min((c >> 8) & 255, c & 255)) <= 200) continue;
                    if (x < l) l = x; if (x > r) r = x; if (y > bot) bot = y;
                }
            float rad = (r - l + 1) / 2f;
            eyes[e, 0] = (l + r) / 2f; eyes[e, 1] = bot - rad + 0.5f; eyes[e, 2] = rad > 0 ? rad - 1.5f : 0;
        }
        Func<int, int, bool> inEye = (x, y) => {
            for (int e = 0; e < 2; e++) {
                float dx = x - eyes[e, 0], dy = y - eyes[e, 1];
                if (dx * dx + dy * dy <= eyes[e, 2] * eyes[e, 2]) return true;
            }
            return false;
        };

        const float bgR = 12, bgG = 11, bgB = 16;   // badge colour, removed from blended edge pixels
        var outPx = new int[n];
        int minX = w, minY = h, maxX = -1, maxY = -1;
        for (int i = 0; i < n; i++) {
            int c = px[i];
            float r = (c >> 16) & 255, g = (c >> 8) & 255, bl = c & 255;
            float a;
            if ((bg[i] || near[i]) && !inEye(i % w, i / w)) a = Math.Min(1f, Math.Max(0f, (mx[i] - Lo) / (Hi - Lo)));
            else a = 1f;
            if (a <= 0f) { outPx[i] = 0; continue; }
            if (a < 1f) {   // un-blend the dark background so edges carry the pure figure colour
                r = (r - (1 - a) * bgR) / a; g = (g - (1 - a) * bgG) / a; bl = (bl - (1 - a) * bgB) / a;
            }
            int A = (int)Math.Round(a * 255);
            int R = Clamp(r), G = Clamp(g), B = Clamp(bl);
            outPx[i] = (A << 24) | (R << 16) | (G << 8) | B;
            if (A >= 26) {
                int x = i % w, y = i / w;
                if (x < minX) minX = x; if (x > maxX) maxX = x;
                if (y < minY) minY = y; if (y > maxY) maxY = y;
            }
        }

        int fw = maxX - minX + 1, fh = maxY - minY + 1;
        int side = (int)Math.Ceiling(Math.Max(fw, fh) / fill);
        int ox = minX - (side - fw) / 2, oy = minY - (side - fh) / 2;
        var m = new Bitmap(side, side, PixelFormat.Format32bppArgb);
        var md = m.LockBits(new Rectangle(0, 0, side, side), ImageLockMode.WriteOnly, PixelFormat.Format32bppArgb);
        var row = new int[side];
        for (int y = 0; y < side; y++) {
            int sy = y + oy;
            for (int x = 0; x < side; x++) {
                int sx = x + ox;
                row[x] = (sx >= 0 && sx < w && sy >= 0 && sy < h) ? outPx[sy * w + sx] : 0;
            }
            Marshal.Copy(row, 0, md.Scan0 + y * md.Stride, side);
        }
        m.UnlockBits(md);
        return m;
    }

    static int Clamp(float v) { return (int)Math.Min(255, Math.Max(0, Math.Round(v))); }

    static Bitmap Scale(Bitmap m, int size) {
        var o = new Bitmap(size, size, PixelFormat.Format32bppPArgb);
        using (var g = Graphics.FromImage(o)) {
            g.Clear(Color.Transparent);
            g.CompositingMode = CompositingMode.SourceCopy;
            g.InterpolationMode = InterpolationMode.HighQualityBicubic;
            g.PixelOffsetMode = PixelOffsetMode.HighQuality;
            g.SmoothingMode = SmoothingMode.HighQuality;
            using (var ia = new ImageAttributes()) {
                ia.SetWrapMode(WrapMode.TileFlipXY);
                g.DrawImage(m, new Rectangle(0, 0, size, size), 0, 0, m.Width, m.Height, GraphicsUnit.Pixel, ia);
            }
        }
        var n = new Bitmap(size, size, PixelFormat.Format32bppArgb);
        using (var g = Graphics.FromImage(n)) { g.CompositingMode = CompositingMode.SourceCopy; g.DrawImage(o, 0, 0, size, size); }
        o.Dispose();
        return n;
    }

    // Unsharp mask on colour only (alpha kept): keeps eyes / aperture blades crisp at tray sizes.
    static void Sharpen(Bitmap b, float amount) {
        int w = b.Width, h = b.Height;
        var src = new Color[w, h];
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) src[x, y] = b.GetPixel(x, y);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                Color c = src[x, y];
                if (c.A == 0) continue;
                float r = 0, gg = 0, bb = 0, wsum = 0;
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        int xx = Math.Min(w - 1, Math.Max(0, x + dx)), yy = Math.Min(h - 1, Math.Max(0, y + dy));
                        Color n = src[xx, yy];
                        if (n.A < 128) n = c;
                        float k = (dx == 0 && dy == 0) ? 4 : (dx == 0 || dy == 0) ? 2 : 1;
                        r += n.R * k; gg += n.G * k; bb += n.B * k; wsum += k;
                    }
                Func<float, float, int> U = (v, blur) => (int)Math.Min(255, Math.Max(0, Math.Round(v + (v - blur) * amount)));
                b.SetPixel(x, y, Color.FromArgb(c.A, U(c.R, r / wsum), U(c.G, gg / wsum), U(c.B, bb / wsum)));
            }
    }

    public static void Build(string src, string outPath, int[] sizes, float fill) {
        using (Bitmap m = Master(src, fill)) {
            var pngs = new List<byte[]>();
            foreach (int s in sizes) {
                using (Bitmap f = Scale(m, s)) {
                    if (s <= 20) Sharpen(f, 0.7f);
                    else if (s <= 32) Sharpen(f, 0.45f);
                    else if (s <= 64) Sharpen(f, 0.2f);
                    using (var ms = new MemoryStream()) { f.Save(ms, ImageFormat.Png); pngs.Add(ms.ToArray()); }
                }
            }
            using (var fs = new FileStream(outPath, FileMode.Create))
            using (var w = new BinaryWriter(fs)) {
                w.Write((ushort)0); w.Write((ushort)1); w.Write((ushort)sizes.Length);
                int offset = 6 + 16 * sizes.Length;
                for (int i = 0; i < sizes.Length; i++) {
                    byte wh = (byte)(sizes[i] >= 256 ? 0 : sizes[i]);
                    w.Write(wh); w.Write(wh); w.Write((byte)0); w.Write((byte)0);
                    w.Write((ushort)1); w.Write((ushort)32);
                    w.Write(pngs[i].Length); w.Write(offset);
                    offset += pngs[i].Length;
                }
                foreach (var p in pngs) w.Write(p);
            }
        }
    }
}
'@
$Out = [System.IO.Path]::GetFullPath($Out)
[OwlIco]::Build((Resolve-Path $Src).Path, $Out, [int[]](16, 20, 24, 32, 40, 48, 64, 96, 128, 256), [float]$Fill)
"Wrote $Out ($((Get-Item $Out).Length) bytes)"
