# Gera include/CydBirutaArt.h (tema GATINHO da CYD) a partir das artes em cyd/art/.
#
# A Biruta e recortada de biruta.jpeg (fundo preto) e fica sempre no mesmo lugar, por
# cima de um de quatro cenarios sem gata (CydCat.h escolhe pela hora e pelo clima):
#   0 NOITE        noite sem chuva: fundo_noite.jpeg
#   1 SOL          dia sem chuva:   fundo_sol.jpeg
#   2 CHUVA        dia com chuva:   fundo_chuva.jpeg
#   3 NOITE_CHUVA  noite com chuva: fundo_noite_chuva.jpeg
# Os cenarios sao quadrados: no centro ficam na mesma escala da gata e nas bordas sao
# esticados para completar a tela (mais larga). A noite a gata fica um pouco mais
# escura e azulada, como nas artes com cenario.
#
# Expressoes (artes com a gata na mesma pose, fundo preto): so o pedaco que muda vira
# um remendo por cenario: muito feliz, brava, dormindo, surpresa, boca fechada, boca meio aberta.
#
# O que sai, para cada cenario k:
#   - BG_k: a tela 320x240 inteira, RGB565 na ordem do host, com pontilhado.
#   - LID_L_k / LID_R_k: os olhos "apagados" (pelo preenchido), para piscar.
#   - FACE_*_k / MOUTH_*_k: os remendos das expressoes.
# e a geometria dos olhos (igual em todos), em pixels da tela.
#
# Uso (PowerShell 5.1, sem instalar nada):  .\cyd\tools\gera-biruta.ps1
# Previas em cyd\build\previa-*.png.
param(
    [string]$ArtDir = (Join-Path $PSScriptRoot '..\art'),
    [string]$Header = (Join-Path $PSScriptRoot '..\..\include\CydBirutaArt.h'),
    [string]$Preview = (Join-Path $PSScriptRoot '..\build')
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $Preview | Out-Null

Add-Type -IgnoreWarnings -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Imaging;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;

public static class BirutaGen {
    // Tela da CYD
    const int W = 320, H = 240;
    // Posicao da arte na tela: centro entre os olhos vai para x=160; a base das
    // patinhas fica em BOTTOM_Y.
    const double ART_CX = 799, ART_BOTTOM = 1462, SCALE = 0.130;
    const int BOTTOM_Y = 207;
    // Iris medidas na arte (bbox dos pixels azuis).
    static readonly double[] EYE_ART = { 533.5, 698, 125.5, 117,   1064, 700, 124, 117 };


    // Cenario esticado: fora de [XL, XR] x [YT, YB] (tela) so ha cenario na arte.
    const double XL = 82, XR = 238, YT = 29.3, YB = 211.9, BAND_X = 6, BAND_Y = 4;

    static double SX(double ax) { return 160 + (ax - ART_CX) * SCALE; }
    static double SY(double ay) { return BOTTOM_Y - (ART_BOTTOM - ay) * SCALE; }
    // Borda do pixel de tela -> coordenada da arte (a gata, sem esticar).
    static double LX(double x) { return ART_CX + (x - 160) / SCALE; }
    static double LY(double y) { return ART_BOTTOM + (y - BOTTOM_Y) / SCALE; }
    static double Smooth(double t) { t = Clamp(t, 0, 1); return t * t * (3 - 2 * t); }
    // Borda do pixel de tela -> coordenada da arte para o cenario (esticado fora do centro).
    static double MX(double x) {
        double lin = LX(x), aL = LX(XL), aR = LX(XR);
        double left = aL * x / XL, right = aR + (1600 - aR) * (x - XR) / (W - XR);
        double v = lin;
        if (x < XL + BAND_X) { double t = Smooth((x - (XL - BAND_X)) / (2 * BAND_X)); v = left * (1 - t) + lin * t; }
        else if (x > XR - BAND_X) { double t = Smooth((x - (XR - BAND_X)) / (2 * BAND_X)); v = lin * (1 - t) + right * t; }
        return Clamp(v, 0, 1600);
    }
    static double MY(double y) {
        double lin = LY(y), aT = LY(YT), aB = LY(YB);
        double top = aT * y / YT, bot = aB + (1600 - aB) * (y - YB) / (H - YB);
        double v = lin;
        if (y < YT + BAND_Y) { double t = Smooth((y - (YT - BAND_Y)) / (2 * BAND_Y)); v = top * (1 - t) + lin * t; }
        else if (y > YB - BAND_Y) { double t = Smooth((y - (YB - BAND_Y)) / (2 * BAND_Y)); v = lin * (1 - t) + bot * t; }
        return Clamp(v, 0, 1600);
    }

    static int aw, ah;

    static byte[] Load(string path) {
        Bitmap bmp = new Bitmap(path);
        aw = bmp.Width; ah = bmp.Height;
        BitmapData d = bmp.LockBits(new Rectangle(0, 0, aw, ah), ImageLockMode.ReadOnly, PixelFormat.Format24bppRgb);
        byte[] px = new byte[aw * ah * 3];
        for (int y = 0; y < ah; y++) Marshal.Copy(d.Scan0 + y * d.Stride, px, y * aw * 3, aw * 3);
        bmp.UnlockBits(d);
        bmp.Dispose();
        return px;
    }
    static int MaxC(byte[] px, int p) { int i = p * 3; return Math.Max(px[i], Math.Max(px[i + 1], px[i + 2])); }

    static readonly int[] BAYER = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
    static ushort To565(double r, double g, double b, int x, int y) {
        double d = (BAYER[(y & 3) * 4 + (x & 3)] + 0.5) / 16.0;
        int R = (int)Math.Floor(Clamp(r, 0, 255) / 255.0 * 31 + d);
        int G = (int)Math.Floor(Clamp(g, 0, 255) / 255.0 * 63 + d);
        int B = (int)Math.Floor(Clamp(b, 0, 255) / 255.0 * 31 + d);
        if (R > 31) R = 31; if (G > 63) G = 63; if (B > 31) B = 31;
        return (ushort)((R << 11) | (G << 5) | B);
    }
    static double Clamp(double v, double a, double b) { return v < a ? a : (v > b ? b : v); }

    // Recorte da gata na arte original: alfa por pixel (0 = fundo).
    static float[] CatMask(byte[] orig, bool keepAll) {
        int n = aw * ah;
        // 1) Fundo: preto quase puro ligado a borda.
        bool[] bg = new bool[n];
        Stack<int> st = new Stack<int>();
        for (int x = 0; x < aw; x++) { st.Push(x); st.Push((ah - 1) * aw + x); }
        for (int y = 0; y < ah; y++) { st.Push(y * aw); st.Push(y * aw + aw - 1); }
        while (st.Count > 0) {
            int p = st.Pop(); if (bg[p] || MaxC(orig, p) >= 44) continue;
            bg[p] = true; int x = p % aw, y = p / aw;
            if (x > 0) st.Push(p - 1); if (x < aw - 1) st.Push(p + 1);
            if (y > 0) st.Push(p - aw); if (y < ah - 1) st.Push(p + aw);
        }
        // 2) So a maior ilha (tira os brilhos soltos; o firmware desenha os seus).
        int[] label = new int[n]; int best = -1, bestSize = 0, next = 0;
        Queue<int> q = new Queue<int>();
        for (int p0 = 0; p0 < n; p0++) {
            if (bg[p0] || label[p0] != 0) continue;
            next++; int size = 0; label[p0] = next; q.Enqueue(p0);
            while (q.Count > 0) {
                int p = q.Dequeue(); size++; int x = p % aw, y = p / aw;
                int[] nb = { x > 0 ? p - 1 : -1, x < aw - 1 ? p + 1 : -1, y > 0 ? p - aw : -1, y < ah - 1 ? p + aw : -1 };
                foreach (int m in nb) if (m >= 0 && !bg[m] && label[m] == 0) { label[m] = next; q.Enqueue(m); }
            }
            if (size > bestSize) { bestSize = size; best = next; }
        }
        // keepAll: as outras ilhas (nuvenzinhas de bufo da brava, "!" da surpresa) ficam, com alfa pelo
        // brilho em todos os pixels (o miolo preto delas some).
        bool[] loose = new bool[n];
        for (int p = 0; p < n; p++) if (!bg[p] && label[p] != best) { if (keepAll) loose[p] = true; else bg[p] = true; }
        // 3) Borda (ate 3 px do fundo): alfa pelo brilho, pois a arte esta sobre preto.
        int[] dist = new int[n];
        for (int p = 0; p < n; p++) dist[p] = bg[p] || loose[p] ? 0 : 99;
        for (int pass = 0; pass < 3; pass++)
            for (int y = 1; y < ah - 1; y++) for (int x = 1; x < aw - 1; x++) {
                int p = y * aw + x; if (dist[p] == 0) continue;
                int m = Math.Min(Math.Min(dist[p - 1], dist[p + 1]), Math.Min(dist[p - aw], dist[p + aw])) + 1;
                if (m < dist[p]) dist[p] = m;
            }
        float[] a = new float[n];
        for (int p = 0; p < n; p++) {
            if (bg[p]) continue;
            a[p] = (float)(loose[p] || dist[p] <= 3 ? Clamp(MaxC(orig, p) / 110.0, 0, 1) : 1);
        }
        return a;
    }

    // Media de uma caixa da arte [x0,x1) x [y0,y1) (pesos fracionarios nas bordas).
    // Com alpha != null soma cor*alfa (pre-multiplicada) e devolve tambem o alfa medio.
    static void Box(float[] r, float[] g, float[] b, float[] alpha, double x0, double x1, double y0, double y1,
                    out double or, out double og, out double ob, out double oa) {
        double sr = 0, sg = 0, sb = 0, sa = 0, wsum = 0;
        for (int ay = (int)Math.Floor(y0); ay < y1; ay++) {
            double wy = Math.Min(ay + 1, y1) - Math.Max(ay, y0); if (wy <= 0) continue;
            for (int ax = (int)Math.Floor(x0); ax < x1; ax++) {
                double wx = Math.Min(ax + 1, x1) - Math.Max(ax, x0); if (wx <= 0) continue;
                double ww = wx * wy; wsum += ww;
                if (ax < 0 || ay < 0 || ax >= aw || ay >= ah) continue;
                int p = ay * aw + ax;
                double k = alpha != null ? alpha[p] : 1;
                sr += r[p] * k * ww; sg += g[p] * k * ww; sb += b[p] * k * ww; sa += k * ww;
            }
        }
        if (wsum > 0) { sr /= wsum; sg /= wsum; sb /= wsum; sa /= wsum; }
        or = sr; og = sg; ob = sb; oa = sa;
    }

    static void Channels(byte[] px, out float[] r, out float[] g, out float[] b) {
        int n = aw * ah; r = new float[n]; g = new float[n]; b = new float[n];
        for (int p = 0; p < n; p++) { b[p] = px[p * 3]; g[p] = px[p * 3 + 1]; r[p] = px[p * 3 + 2]; }
    }

    // Gata de uma arte sobre preto, ja reduzida para a tela dentro de rc (x, y, w, h):
    // cor pre-multiplicada (r, g, b) e alfa.
    static double[][] CatLayer(byte[] img, float[] mask, int[] rc) {
        float[] r, g, b; Channels(img, out r, out g, out b);
        // a arte esta sobre preto: a cor ja vem multiplicada pelo alfa
        int n = aw * ah;
        for (int p = 0; p < n; p++) if (mask[p] <= 0) { r[p] = g[p] = b[p] = 0; }
        int w = rc[2], h = rc[3];
        double[][] o = { new double[w * h], new double[w * h], new double[w * h], new double[w * h] };
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            int tx = rc[0] + x, ty = rc[1] + y, i = y * w + x;
            double cr, cg, cb, ca, unused, d1, d2;
            Box(r, g, b, null, LX(tx), LX(tx + 1), LY(ty), LY(ty + 1), out cr, out cg, out cb, out unused);
            Box(mask, mask, mask, null, LX(tx), LX(tx + 1), LY(ty), LY(ty + 1), out ca, out d1, out d2, out unused);
            o[0][i] = cr; o[1][i] = cg; o[2][i] = cb; o[3][i] = ca;
        }
        return o;
    }

    // Cenario sem gata esticado para a tela inteira (MX/MY).
    static double[][] SceneLayer(byte[] scene) {
        float[] r, g, b; Channels(scene, out r, out g, out b);
        double[][] o = { new double[W * H], new double[W * H], new double[W * H] };
        for (int ty = 0; ty < H; ty++) for (int tx = 0; tx < W; tx++) {
            double er, eg, eb, ea;
            Box(r, g, b, null, MX(tx), MX(tx + 1), MY(ty), MY(ty + 1), out er, out eg, out eb, out ea);
            int i = ty * W + tx;
            o[0][i] = er; o[1][i] = eg; o[2][i] = eb;
        }
        return o;
    }
    static string F(string fmt, params object[] a) { return string.Format(System.Globalization.CultureInfo.InvariantCulture, fmt, a); }

    static void Emit(StringBuilder sb, string name, double[][] img, int x0, int y0, int w, int h) {
        sb.Append(F("alignas(4) static const uint16_t {0}[{1} * {2}] = {{\n", name, w, h));
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                int i = y * w + x;
                sb.Append("0x").Append(To565(img[0][i], img[1][i], img[2][i], x0 + x, y0 + y).ToString("X4")).Append(',');
            }
            sb.Append('\n');
        }
        sb.Append("};\n\n");
    }

    public static string Run(string artDir, string headerPath, string previewDir) {
        byte[] orig = Load(Path.Combine(artDir, "biruta.jpeg"));
        float[] mask = CatMask(orig, false);
        double[][] cat = CatLayer(orig, mask, new int[] { 0, 0, W, H });
        int n = aw * ah;
        float[] rainMask = (float[])mask.Clone();  // onde a chuva animada nao cai (gata de qualquer expressao)

        // Expressoes: artes com a gata no mesmo lugar, so o rosto muda. De cada uma sai
        // o pedaco da tela que muda (retangulo na arte: x0, y0, x1, y1), por cenario.
        // A brava leva as nuvenzinhas de bufo e a surpresa o "!" e os risquinhos; o "Zzz" da dormindo sai (o firmware anima os seus).
        string[] exFiles = { "biruta_muito_feliz.jpeg", "biruta_brava.jpeg", "biruta_boca_fechada.jpeg", "biruta_boca_meio_aberta.jpeg", "biruta_dormindo.jpeg", "biruta_surpresa.jpeg" };
        string[] exNames = { "FACE_HAPPY", "FACE_ANGRY", "MOUTH_SMILE", "MOUTH_HALF", "FACE_SLEEP", "FACE_SURPRISE" };
        string[] exSlugs = { "feliz", "brava", "boca-fechada", "boca-meia", "dormindo", "surpresa" };
        double[][] exArt = { new double[] { 300, 530, 1300, 1095 }, new double[] { 60, 50, 1545, 1095 },
                             new double[] { 590, 870, 1010, 1085 }, new double[] { 590, 870, 1010, 1085 },
                             new double[] { 300, 520, 1300, 1095 }, new double[] { 60, 430, 1545, 1095 } };
        int NX = exFiles.Length;
        int[][] exRect = new int[NX][];
        double[][][] exCat = new double[NX][][];
        for (int j = 0; j < NX; j++) {
            int x0 = (int)Math.Floor(SX(exArt[j][0])), y0 = (int)Math.Floor(SY(exArt[j][1]));
            int x1 = (int)Math.Ceiling(SX(exArt[j][2])), y1 = (int)Math.Ceiling(SY(exArt[j][3]));
            exRect[j] = new int[] { x0, y0, x1 - x0, y1 - y0 };
            byte[] ex = Load(Path.Combine(artDir, exFiles[j]));
            float[] m = CatMask(ex, false);
            for (int p = 0; p < n; p++) if (m[p] > rainMask[p]) rainMask[p] = m[p];
            exCat[j] = CatLayer(ex, j == 1 || j == 5 ? CatMask(ex, true) : m, exRect[j]);
        }

        // Cenarios e o ganho de cor da gata em cada um (medido nas artes com gata:
        // de dia quase igual, a noite mais escura e azulada).
        string[] files = { "fundo_noite.jpeg", "fundo_sol.jpeg", "fundo_chuva.jpeg", "fundo_noite_chuva.jpeg" };
        string[] names = { "NOITE", "SOL", "CHUVA", "NOITE_CHUVA" };
        string[] slugs = { "noite", "sol", "chuva", "noite-chuva" };
        double[][] gains = { new double[] { 0.940, 0.926, 0.929 }, new double[] { 1.010, 1.009, 1.004 },
                             new double[] { 0.993, 0.993, 0.993 }, new double[] { 0.940, 0.926, 0.929 } };

        // Retangulos das palpebras (iguais em todos os cenarios).
        List<int[]> rects = new List<int[]>();
        List<double[]> holes = new List<double[]>();  // cx, cy, rx, ry da area refeita
        for (int e = 0; e < 2; e++) {
            double cx = SX(EYE_ART[e * 4]), cy = SY(EYE_ART[e * 4 + 1]);
            double rx = EYE_ART[e * 4 + 2] * SCALE, ry = EYE_ART[e * 4 + 3] * SCALE;
            // Area apagada: a iris mais o contorno escuro e os cilios.
            double mrx = rx + 4.5, mry = ry + 4.5;
            int x0 = (int)Math.Floor(cx - mrx - 3), x1 = (int)Math.Ceiling(cx + mrx + 3);
            int y0 = (int)Math.Floor(cy - mry - 3), y1 = (int)Math.Ceiling(cy + mry + 3);
            rects.Add(new int[] { x0, y0, x1 - x0, y1 - y0 });
            holes.Add(new double[] { cx, cy, mrx, mry });
        }

        StringBuilder sb = new StringBuilder();
        sb.Append("// Gerado por cyd/tools/gera-biruta.ps1 a partir de cyd/art/*.jpeg. Nao editar a mao.\n");
        sb.Append("#pragma once\n#include <stdint.h>\n\nnamespace biruta {\n\n");
        string[] en = { "L", "R" };
        for (int e = 0; e < 2; e++)
            sb.Append(F("constexpr float EYE_{0}_CX = {1:0.00}f, EYE_{0}_CY = {2:0.00}f, EYE_{0}_RX = {3:0.00}f, EYE_{0}_RY = {4:0.00}f;\n",
                en[e], SX(EYE_ART[e * 4]), SY(EYE_ART[e * 4 + 1]), EYE_ART[e * 4 + 2] * SCALE, EYE_ART[e * 4 + 3] * SCALE));
        string[] pnames = { "LID_L", "LID_R" };
        for (int k = 0; k < 2; k++)
            sb.Append(F("constexpr int {0}_X = {1}, {0}_Y = {2}, {0}_W = {3}, {0}_H = {4};\n", pnames[k], rects[k][0], rects[k][1], rects[k][2], rects[k][3]));
        sb.Append("// Expressoes (muito feliz, brava, dormindo, surpresa) e bocas (fechada sorrindo, meio aberta).\n");
        for (int j = 0; j < NX; j++)
            sb.Append(F("constexpr int {0}_X = {1}, {0}_Y = {2}, {0}_W = {3}, {0}_H = {4};\n", exNames[j], exRect[j][0], exRect[j][1], exRect[j][2], exRect[j][3]));
        // Onde a gata esta em cada linha da tela (sem os bigodes): a chuva animada nao cai ali.
        {
            int[] minX = new int[ah], maxX = new int[ah];
            for (int y = 0; y < ah; y++) { minX[y] = int.MaxValue; maxX[y] = -1; }
            for (int y = 9; y < ah - 9; y++) for (int x = 9; x < aw - 9; x++) {
                int p = y * aw + x;
                if (rainMask[p] < 0.5f || rainMask[p - 9 * aw] < 0.5f || rainMask[p + 9 * aw] < 0.5f || rainMask[p - 9] < 0.5f || rainMask[p + 9] < 0.5f) continue;
                if (x < minX[y]) minX[y] = x; if (x > maxX[y]) maxX[y] = x;
            }
            int[] cl = new int[H], cr = new int[H];
            for (int ty = 0; ty < H; ty++) {
                int lo = int.MaxValue, hi = -1;
                for (int ay = (int)Math.Floor(LY(ty)); ay < LY(ty + 1); ay++) {
                    if (ay < 0 || ay >= ah || maxX[ay] < 0) continue;
                    lo = Math.Min(lo, minX[ay]); hi = Math.Max(hi, maxX[ay]);
                }
                if (hi < 0) { cl[ty] = 1000; cr[ty] = -1000; }
                else { cl[ty] = (int)Math.Floor(SX(lo)) - 1; cr[ty] = (int)Math.Ceiling(SX(hi)) + 1; }
            }
            sb.Append("// Colunas ocupadas pela gata em cada linha (sem bigodes); vazia: L > R.\n");
            sb.Append("static const int16_t CAT_L[240] = {");
            for (int ty = 0; ty < H; ty++) sb.Append(cl[ty]).Append(ty + 1 < H ? "," : "};\n");
            sb.Append("static const int16_t CAT_R[240] = {");
            for (int ty = 0; ty < H; ty++) sb.Append(cr[ty]).Append(ty + 1 < H ? "," : "};\n");
        }
        sb.Append("\n// Cenarios: 0 NOITE, 1 SOL (dia), 2 CHUVA (dia), 3 NOITE_CHUVA.\n");
        sb.Append("constexpr int ART_COUNT = 4;\n");
        for (int k = 0; k < 4; k++) sb.Append(F("constexpr int ART_{0} = {1};\n", names[k], k));
        sb.Append("\n");

        for (int k = 0; k < 4; k++) {
            double[][] scene = SceneLayer(Load(Path.Combine(artDir, files[k])));
            double[] gain = gains[k];
            // { R, G, B, cenario R, G, B } na tela inteira
            double[][] img = new double[6][];
            for (int c = 0; c < 6; c++) img[c] = new double[W * H];
            for (int i = 0; i < W * H; i++) {
                double a = cat[3][i];
                for (int c = 0; c < 3; c++) { img[c][i] = cat[c][i] * gain[c] + (1 - a) * scene[c][i]; img[3 + c][i] = scene[c][i]; }
            }
            sb.Append(F("// --- {0} ({1}; ganho da gata {2:0.000} {3:0.000} {4:0.000}) ---\n", names[k], files[k], gain[0], gain[1], gain[2]));
            Emit(sb, "BG_" + k, img, 0, 0, W, H);
            List<double[][]> pts = new List<double[][]>();
            for (int j = 0; j < 2; j++) {
                int[] rc = rects[j]; double[] hl = holes[j];
                double[][] pt = Inpaint(img[0], img[1], img[2], rc[0], rc[1], rc[2], rc[3], hl[0], hl[1], hl[2], hl[3]);
                pts.Add(pt);
                Emit(sb, pnames[j] + "_" + k, pt, rc[0], rc[1], rc[2], rc[3]);
            }
            SavePreview(Path.Combine(previewDir, "previa-" + slugs[k] + ".png"), img[0], img[1], img[2], null, null);
            if (k == 1) SavePreview(Path.Combine(previewDir, "previa-sol-fechada.png"), img[0], img[1], img[2], rects, pts);
            // Expressoes: a gata da arte da expressao (com a cor deste cenario) sobre o
            // cenario; a borda do retangulo esmaece para o fundo normal.
            for (int j = 0; j < NX; j++) {
                int[] rc = exRect[j]; double[][] ec = exCat[j];
                int w = rc[2], h = rc[3];
                double[][] pt = { new double[w * h], new double[w * h], new double[w * h] };
                for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
                    int li = y * w + x, i = (rc[1] + y) * W + rc[0] + x;
                    double a = ec[3][li];
                    double fade = Clamp((Math.Min(Math.Min(x, w - 1 - x), Math.Min(y, h - 1 - y)) + 0.5) / 4.0, 0, 1);
                    for (int c = 0; c < 3; c++) {
                        double e = ec[c][li] * gain[c] + (1 - a) * img[3 + c][i];
                        pt[c][li] = img[c][i] * (1 - fade) + e * fade;
                    }
                }
                Emit(sb, exNames[j] + "_" + k, pt, rc[0], rc[1], w, h);
                if (exNames[j].StartsWith("FACE") || k == 1)
                    SavePreview(Path.Combine(previewDir, "previa-" + exSlugs[j] + "-" + slugs[k] + ".png"), img[0], img[1], img[2],
                                new List<int[]> { rc }, new List<double[][]> { pt });
            }
        }
        sb.Append("static const uint16_t* const BG[ART_COUNT] = {BG_0, BG_1, BG_2, BG_3};\n");
        sb.Append("static const uint16_t* const LID_L[ART_COUNT] = {LID_L_0, LID_L_1, LID_L_2, LID_L_3};\n");
        sb.Append("static const uint16_t* const LID_R[ART_COUNT] = {LID_R_0, LID_R_1, LID_R_2, LID_R_3};\n");
        for (int j = 0; j < NX; j++)
            sb.Append(F("static const uint16_t* const {0}[ART_COUNT] = {{{0}_0, {0}_1, {0}_2, {0}_3}};\n", exNames[j]));
        sb.Append("\n}  // namespace biruta\n");
        File.WriteAllText(headerPath, sb.ToString(), new UTF8Encoding(false));
        return "ok: " + headerPath;
    }
    // Preenche o elipse (cx,cy,rx,ry) pela media dos vizinhos (difusao), partindo
    // da borda do retangulo; fora do elipse fica a imagem original.
    static double[][] Inpaint(double[] R, double[] G, double[] B, int x0, int y0, int w, int h,
                              double cx, double cy, double rx, double ry) {
        double[][] c = new double[3][]; bool[] hole = new bool[w * h];
        for (int k = 0; k < 3; k++) c[k] = new double[w * h];
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            int i = y * w + x, s = (y0 + y) * W + (x0 + x);
            c[0][i] = R[s]; c[1][i] = G[s]; c[2][i] = B[s];
            double dx = (x0 + x + 0.5 - cx) / rx, dy = (y0 + y + 0.5 - cy) / ry;
            hole[i] = dx * dx + dy * dy <= 1 && x > 0 && y > 0 && x < w - 1 && y < h - 1;
        }
        for (int it = 0; it < 4000; it++) {
            for (int y = 1; y < h - 1; y++) for (int x = 1; x < w - 1; x++) {
                int i = y * w + x; if (!hole[i]) continue;
                for (int k = 0; k < 3; k++) c[k][i] = (c[k][i - 1] + c[k][i + 1] + c[k][i - w] + c[k][i + w]) * 0.25;
            }
        }
        return c;
    }

    static void SavePreview(string path, double[] R, double[] G, double[] B, List<int[]> rects, List<double[][]> pts) {
        double[] r = (double[])R.Clone(), g = (double[])G.Clone(), b = (double[])B.Clone();
        if (rects != null) for (int k = 0; k < rects.Count; k++) {
            int[] rc = rects[k];
            for (int y = 0; y < rc[3]; y++) for (int x = 0; x < rc[2]; x++) {
                int i = (rc[1] + y) * W + rc[0] + x, j = y * rc[2] + x;
                r[i] = pts[k][0][j]; g[i] = pts[k][1][j]; b[i] = pts[k][2][j];
            }
        }
        Bitmap o = new Bitmap(W * 2, H * 2, PixelFormat.Format24bppRgb);
        for (int y = 0; y < H * 2; y++) for (int x = 0; x < W * 2; x++) {
            int i = (y / 2) * W + x / 2;
            ushort c = To565(r[i], g[i], b[i], x / 2, y / 2);
            int rr = ((c >> 11) & 31) * 255 / 31, gg = ((c >> 5) & 63) * 255 / 63, bb = (c & 31) * 255 / 31;
            o.SetPixel(x, y, Color.FromArgb(rr, gg, bb));
        }
        o.Save(path, ImageFormat.Png);
    }
}
'@
[BirutaGen]::Run((Resolve-Path $ArtDir).Path, [IO.Path]::GetFullPath($Header), (Resolve-Path $Preview).Path)
