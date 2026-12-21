# Gera include/CydBirutaFont.h: fontes lisas (16 tons de alfa) para o tema GATINHO da
# CYD, a partir da Open Sans SemiBold (cyd/art/open-sans-600.woff, licenca Apache 2.0,
# copiada do Arduino IDE). Inclui os acentos do portugues (Latin-1) e algumas
# pontuacoes tipograficas.
#
# Uso (PowerShell 5.1, sem instalar nada):  .\cyd\tools\gera-fonte.ps1
# Previa em cyd\build\previa-fonte.png.
param(
    [string]$Woff = (Join-Path $PSScriptRoot '..\art\open-sans-600.woff'),
    [string]$Header = (Join-Path $PSScriptRoot '..\..\include\CydBirutaFont.h'),
    [string]$Preview = (Join-Path $PSScriptRoot '..\build')
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $Preview | Out-Null

Add-Type -IgnoreWarnings -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Drawing.Text;
using System.IO;
using System.IO.Compression;
using System.Runtime.InteropServices;
using System.Text;

public static class FontGen {
    static uint U32(byte[] b, int o) { return (uint)(b[o] << 24 | b[o + 1] << 16 | b[o + 2] << 8 | b[o + 3]); }
    static int U16(byte[] b, int o) { return b[o] << 8 | b[o + 1]; }
    static void P32(List<byte> l, uint v) { l.Add((byte)(v >> 24)); l.Add((byte)(v >> 16)); l.Add((byte)(v >> 8)); l.Add((byte)v); }
    static void P16(List<byte> l, int v) { l.Add((byte)(v >> 8)); l.Add((byte)v); }

    // WOFF 1.0 -> TTF (tabelas zlib descompactadas, diretorio refeito).
    public static void WoffToTtf(string woff, string ttf) {
        byte[] b = File.ReadAllBytes(woff);
        if (U32(b, 0) != 0x774F4646) throw new Exception("nao e WOFF");
        uint flavor = U32(b, 4); int num = U16(b, 12);
        List<byte[]> data = new List<byte[]>(); List<uint> tags = new List<uint>(), sums = new List<uint>();
        for (int i = 0; i < num; i++) {
            int e = 44 + i * 20;
            uint tag = U32(b, e), off = U32(b, e + 4), comp = U32(b, e + 8), orig = U32(b, e + 12), sum = U32(b, e + 16);
            byte[] t;
            if (comp < orig) {
                using (MemoryStream ms = new MemoryStream(b, (int)off + 2, (int)comp - 2))
                using (DeflateStream ds = new DeflateStream(ms, CompressionMode.Decompress))
                using (MemoryStream o = new MemoryStream()) { ds.CopyTo(o); t = o.ToArray(); }
            } else { t = new byte[orig]; Array.Copy(b, off, t, 0, orig); }
            if (t.Length != orig) throw new Exception("tamanho errado");
            tags.Add(tag); sums.Add(sum); data.Add(t);
        }
        List<byte> o2 = new List<byte>();
        int es = 0; while ((1 << (es + 1)) <= num) es++;
        P32(o2, flavor); P16(o2, num); P16(o2, (1 << es) * 16); P16(o2, es); P16(o2, num * 16 - (1 << es) * 16);
        int offset = 12 + num * 16;
        for (int i = 0; i < num; i++) {
            P32(o2, tags[i]); P32(o2, sums[i]); P32(o2, (uint)offset); P32(o2, (uint)data[i].Length);
            offset += (data[i].Length + 3) & ~3;
        }
        for (int i = 0; i < num; i++) { o2.AddRange(data[i]); while ((o2.Count & 3) != 0) o2.Add(0); }
        File.WriteAllBytes(ttf, o2.ToArray());
    }

    class G { public int code, w, h, dx, dy, adv4; public byte[] a; }

    static PrivateFontCollection pfc;

    static List<G> Render(FontFamily fam, float px, int[] codes, out int ascent, out int lineH) {
        FontStyle style = fam.IsStyleAvailable(FontStyle.Regular) ? FontStyle.Regular : FontStyle.Bold;
        Font font = new Font(fam, px, style, GraphicsUnit.Pixel);
        double asc = fam.GetCellAscent(style) * px / fam.GetEmHeight(style);
        ascent = (int)Math.Round(asc);
        lineH = (int)Math.Round(fam.GetLineSpacing(style) * px / fam.GetEmHeight(style));
        StringFormat fmt = (StringFormat)StringFormat.GenericTypographic.Clone();
        fmt.FormatFlags |= StringFormatFlags.MeasureTrailingSpaces;
        int pad = (int)(px * 0.6) + 4, size = (int)(px * 2.4) + 2 * pad;
        List<G> list = new List<G>();
        using (Bitmap bmp = new Bitmap(size, size, PixelFormat.Format24bppRgb))
        using (Graphics g = Graphics.FromImage(bmp)) {
            g.TextRenderingHint = TextRenderingHint.AntiAlias;
            g.SmoothingMode = SmoothingMode.HighQuality;
            foreach (int code in codes) {
                string s = char.ConvertFromUtf32(code);
                g.Clear(Color.Black);
                g.DrawString(s, font, Brushes.White, pad, pad, fmt);
                SizeF sz = g.MeasureString(s, font, 1000, fmt);
                BitmapData d = bmp.LockBits(new Rectangle(0, 0, size, size), ImageLockMode.ReadOnly, PixelFormat.Format24bppRgb);
                byte[] raw = new byte[d.Stride * size];
                Marshal.Copy(d.Scan0, raw, 0, raw.Length);
                bmp.UnlockBits(d);
                int x0 = size, y0 = size, x1 = -1, y1 = -1;
                for (int y = 0; y < size; y++) for (int x = 0; x < size; x++)
                    if (raw[y * d.Stride + x * 3 + 2] > 8) { if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
                G gl = new G(); gl.code = code; gl.adv4 = (int)Math.Round(sz.Width * 4);
                if (x1 < 0) { gl.w = 0; gl.h = 0; gl.a = new byte[0]; }
                else {
                    gl.w = x1 - x0 + 1; gl.h = y1 - y0 + 1; gl.dx = x0 - pad; gl.dy = y0 - (int)Math.Round(pad + asc);
                    gl.a = new byte[gl.w * gl.h];
                    for (int y = 0; y < gl.h; y++) for (int x = 0; x < gl.w; x++)
                        gl.a[y * gl.w + x] = (byte)((raw[(y0 + y) * d.Stride + (x0 + x) * 3 + 2] * 15 + 127) / 255);
                }
                list.Add(gl);
            }
        }
        return list;
    }

    static void Emit(StringBuilder sb, string name, List<G> gl, int ascent, int lineH) {
        List<byte> bits = new List<byte>();
        sb.AppendFormat("static const CatGlyph {0}_GLYPHS[] = {{\n", name);
        foreach (G g in gl) {
            sb.AppendFormat("  {{0x{0:X4}, {1}, {2}, {3}, {4}, {5}, {6}}},\n", g.code, g.w, g.h, g.dx, g.dy, g.adv4, bits.Count);
            int n = g.w * g.h;
            for (int i = 0; i < n; i += 2) bits.Add((byte)(g.a[i] << 4 | (i + 1 < n ? g.a[i + 1] : 0)));
        }
        sb.Append("};\n");
        sb.AppendFormat("static const uint8_t {0}_BITS[] = {{\n", name);
        for (int i = 0; i < bits.Count; i++) { sb.Append("0x").Append(bits[i].ToString("X2")).Append(','); if (i % 32 == 31) sb.Append('\n'); }
        sb.Append("};\n");
        sb.AppendFormat("static const CatFont {0} = {{{0}_GLYPHS, {1}, {0}_BITS, {2}, {3}}};\n\n", name, gl.Count, ascent, lineH);
    }

    public static string Run(string woff, string header, string previewDir) {
        string ttf = Path.Combine(Path.GetTempPath(), "cyd-open-sans-600.ttf");
        WoffToTtf(woff, ttf);
        pfc = new PrivateFontCollection();
        pfc.AddFontFile(ttf);
        FontFamily fam = pfc.Families[0];

        List<int> text = new List<int>();
        for (int c = 0x20; c <= 0x7E; c++) text.Add(c);
        for (int c = 0xA0; c <= 0xFF; c++) text.Add(c);
        foreach (int c in new int[] { 0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2026 }) text.Add(c);
        int[] mid = { 0x20, 0x25, 0x2D, 0x2F, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x46, 0xB0 };
        int[] big = { 0x20, 0x2D, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A };

        int a1, l1, a2, l2, a3, l3;
        List<G> fText = Render(fam, 15f, text.ToArray(), out a1, out l1);
        List<G> fMid = Render(fam, 19f, mid, out a2, out l2);
        List<G> fBig = Render(fam, 34f, big, out a3, out l3);

        StringBuilder sb = new StringBuilder();
        sb.Append("// Gerado por cyd/tools/gera-fonte.ps1 (Open Sans SemiBold, Apache 2.0). Nao editar a mao.\n");
        sb.Append("#pragma once\n#include <stdint.h>\n\nnamespace biruta {\n\n");
        sb.Append("// dx/dy: canto do bitmap em relacao a caneta na linha de base; adv4: avanco em 1/4 px;\n");
        sb.Append("// off: inicio no vetor de bits (4 bits de alfa por pixel, 2 por byte).\n");
        sb.Append("struct CatGlyph { uint16_t code; uint8_t w, h; int8_t dx, dy; uint8_t adv4; uint32_t off; };\n");
        sb.Append("struct CatFont { const CatGlyph* glyphs; uint16_t count; const uint8_t* bits; uint8_t ascent, lineH; };\n\n");
        Emit(sb, "FONT_TEXT", fText, a1, l1);
        Emit(sb, "FONT_MID", fMid, a2, l2);
        Emit(sb, "FONT_BIG", fBig, a3, l3);
        sb.Append("}  // namespace biruta\n");
        File.WriteAllText(header, sb.ToString(), new UTF8Encoding(false));

        // previa
        Bitmap pv = new Bitmap(640, 220, PixelFormat.Format24bppRgb);
        using (Graphics g = Graphics.FromImage(pv)) g.Clear(Color.FromArgb(20, 28, 46));
        DrawLine(pv, fText, a1, 6, 6, "T\u00e1 tarde. Voc\u00ea n\u00e3o \u00e9 coruja, a\u00e7\u00e3o! \u00e7\u00c7 \u00c3\u00d5 \u00e0\u00e9\u2026\u201coi\u201d \u2014 23\u00b0C");
        DrawLine(pv, fText, a1, 6, 6 + l1, "ABCDEFGHIJKLMNOPQRSTUVWXYZ abcdefghijklmnopqrstuvwxyz 0123456789");
        DrawLine(pv, fMid, a2, 6, 60, "23\u00b0C 18:45 -5\u00b0F 25%");
        DrawLine(pv, fBig, a3, 6, 100, "19:29 08:05");
        pv.Save(Path.Combine(previewDir, "previa-fonte.png"), ImageFormat.Png);
        return "ok: " + header + " (text " + fText.Count + " glifos, asc " + a1 + ", linha " + l1 + "; big asc " + a3 + ")";
    }

    static void DrawLine(Bitmap pv, List<G> f, int asc, int x, int top, string s) {
        double pen = x; int baseY = top + asc;
        for (int i = 0; i < s.Length; i++) {
            int code = s[i]; G g = f.Find(q => q.code == code);
            if (g == null) { pen += 6; continue; }
            int gx = (int)Math.Round(pen) + g.dx, gy = baseY + g.dy;
            for (int y = 0; y < g.h; y++) for (int xx = 0; xx < g.w; xx++) {
                int a = g.a[y * g.w + xx]; if (a == 0) continue;
                int X = gx + xx, Y = gy + y; if (X < 0 || Y < 0 || X >= pv.Width || Y >= pv.Height) continue;
                Color c = pv.GetPixel(X, Y); double t = a / 15.0;
                pv.SetPixel(X, Y, Color.FromArgb((int)(c.R + (255 - c.R) * t), (int)(c.G + (255 - c.G) * t), (int)(c.B + (255 - c.B) * t)));
            }
            pen += g.adv4 / 4.0;
        }
    }
}
'@
[FontGen]::Run((Resolve-Path $Woff).Path, [IO.Path]::GetFullPath($Header), (Resolve-Path $Preview).Path)
