#pragma once

// Tema GATINHO na ESP32 CYD: a Biruta (arte em cyd/art/biruta.jpeg) desenhada na
// resolucao real do painel, 320x240, em vez do canvas 160x128 ampliado.
//
// A arte vira uma imagem fixa da tela inteira (CydBirutaArt.h, gerada por
// cyd/tools/gera-biruta.ps1) e por cima dela o firmware anima o que muda: olhos
// (piscar, olhar em volta, olhos fechados/felizes/tristes/bravos/X), boca fechada,
// brilhos piscando, icones de atividade, o relogio, o clima, os coracoes da
// bateria social, o botao de menu e o balao de fala.
//
// Segue a regra do projeto (Core decide, ver CLAUDE.md): aqui so se desenha o
// FaceState que a Personality ja escolheu. Notificacoes continuam no desenho
// normal (Face::render), que toma a tela inteira.
//
// Memoria: a tela e montada em faixas de 320 x bandH sobre um buffer emprestado
// (o canvas de 40 KB do ST7735PhysicalDisplay = 320 x 64), entao nao aloca nada.

#include <Arduino.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include "Face.h"
#include "CydBirutaArt.h"
#include "CydBirutaFont.h"

namespace cydcat {

using biruta::CatFont;
using biruta::CatGlyph;

constexpr int SW = 320, SH = 240;

struct Col { uint8_t r, g, b; };

inline uint16_t pack(int r, int g, int b) {
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | ((b & 0xFF) >> 3));
}
inline Col unpack(uint16_t c) {
    int r5 = c >> 11, g6 = (c >> 5) & 63, b5 = c & 31;
    return Col{(uint8_t)((r5 << 3) | (r5 >> 2)), (uint8_t)((g6 << 2) | (g6 >> 4)), (uint8_t)((b5 << 3) | (b5 >> 2))};
}
// a: 0..256
inline void blend(uint16_t& d, Col c, int a) {
    if (a <= 0) return;
    if (a >= 256) { d = pack(c.r, c.g, c.b); return; }
    Col o = unpack(d);
    int r = o.r + (((c.r - o.r) * a) >> 8), g = o.g + (((c.g - o.g) * a) >> 8), b = o.b + (((c.b - o.b) * a) >> 8);
    d = pack(r, g, b);
}
// Cobertura de um pixel a distancia d (negativa = dentro) da borda: 0..256.
inline int cov(float d) {
    float c = 0.5f - d;
    return c <= 0 ? 0 : (c >= 1 ? 256 : (int)(c * 256.0f));
}
inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }

inline uint32_t nextCp(const char*& s) {
    uint8_t c = (uint8_t)*s;
    if (!c) return 0;
    s++;
    if (c < 0x80) return c;
    if ((c & 0xE0) == 0xC0 && ((uint8_t)s[0] & 0xC0) == 0x80) {
        uint32_t cp = ((c & 0x1F) << 6) | ((uint8_t)s[0] & 0x3F);
        s += 1;
        return cp;
    }
    if ((c & 0xF0) == 0xE0 && ((uint8_t)s[0] & 0xC0) == 0x80 && ((uint8_t)s[1] & 0xC0) == 0x80) {
        uint32_t cp = ((c & 0x0F) << 12) | (((uint8_t)s[0] & 0x3F) << 6) | ((uint8_t)s[1] & 0x3F);
        s += 2;
        return cp;
    }
    while (((uint8_t)*s & 0xC0) == 0x80) s++;  // emoji e afins: pula a sequencia
    return '?';
}

inline const CatGlyph* findGlyph(const CatFont& f, uint32_t cp) {
    int lo = 0, hi = f.count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        uint32_t c = f.glyphs[mid].code;
        if (c == cp) return &f.glyphs[mid];
        if (c < cp) lo = mid + 1; else hi = mid - 1;
    }
    return nullptr;
}
inline const CatGlyph* glyphOrQ(const CatFont& f, uint32_t cp) {
    const CatGlyph* g = findGlyph(f, cp);
    return g ? g : findGlyph(f, '?');
}
inline float textWidth(const CatFont& f, const char* s, const char* end = nullptr) {
    float w = 0;
    while (*s && (!end || s < end)) {
        const CatGlyph* g = glyphOrQ(f, nextCp(s));
        if (g) w += g->adv4 * 0.25f;
    }
    return w;
}

// Uma faixa da tela: linhas [y0, y1), 320 pixels por linha.
struct Painter {
    uint16_t* px;
    int y0, y1;

    uint16_t& at(int x, int y) { return px[(y - y0) * SW + x]; }

    bool rows(float top, float bot, int& ya, int& yb) const {
        ya = (int)floorf(top);
        yb = (int)ceilf(bot);
        if (ya < y0) ya = y0;
        if (yb > y1 - 1) yb = y1 - 1;
        return ya <= yb;
    }
    static void cols(float l, float r, int& xa, int& xb) {
        xa = (int)floorf(l);
        xb = (int)ceilf(r);
        if (xa < 0) xa = 0;
        if (xb > SW - 1) xb = SW - 1;
    }

    // Circulo cheio; soft = largura da borda suave (1 = antisserrilhado, maior = brilho).
    void circle(float cx, float cy, float r, Col c, int alpha = 256, float soft = 1.0f) {
        int ya, yb;
        if (!rows(cy - r - soft, cy + r + soft, ya, yb)) return;
        for (int y = ya; y <= yb; y++) {
            float dy = y + 0.5f - cy, ext = r + soft, h2 = ext * ext - dy * dy;
            if (h2 <= 0) continue;
            float h = sqrtf(h2);
            int xa, xb;
            cols(cx - h, cx + h, xa, xb);
            for (int x = xa; x <= xb; x++) {
                float dx = x + 0.5f - cx;
                int a = cov((sqrtf(dx * dx + dy * dy) - r) / soft);
                if (a) blend(at(x, y), c, (a * alpha) >> 8);
            }
        }
    }

    // Anel (contorno de circulo) de espessura w.
    void ring(float cx, float cy, float r, float w, Col c, int alpha = 256) {
        int ya, yb;
        float ext = r + w;
        if (!rows(cy - ext, cy + ext, ya, yb)) return;
        for (int y = ya; y <= yb; y++) {
            float dy = y + 0.5f - cy;
            int xa, xb;
            cols(cx - ext, cx + ext, xa, xb);
            for (int x = xa; x <= xb; x++) {
                float dx = x + 0.5f - cx;
                int a = cov(fabsf(sqrtf(dx * dx + dy * dy) - r) - w * 0.5f);
                if (a) blend(at(x, y), c, (a * alpha) >> 8);
            }
        }
    }

    static float ellipseDist(float dx, float dy, float rx, float ry) {
        float u = dx / rx, v = dy / ry, k = sqrtf(u * u + v * v);
        if (k < 1e-4f) return -fminf(rx, ry);
        float gx = dx / (rx * rx), gy = dy / (ry * ry), g = sqrtf(gx * gx + gy * gy) / k;
        return (k - 1.0f) / g;
    }

    void ellipse(float cx, float cy, float rx, float ry, Col c, int alpha = 256) {
        int ya, yb;
        if (!rows(cy - ry - 1, cy + ry + 1, ya, yb)) return;
        int xa, xb;
        cols(cx - rx - 1, cx + rx + 1, xa, xb);
        for (int y = ya; y <= yb; y++)
            for (int x = xa; x <= xb; x++) {
                int a = cov(ellipseDist(x + 0.5f - cx, y + 0.5f - cy, rx, ry));
                if (a) blend(at(x, y), c, (a * alpha) >> 8);
            }
    }

    static float rrDist(float px, float py, float cx, float cy, float hw, float hh, float rad) {
        float qx = fabsf(px - cx) - (hw - rad), qy = fabsf(py - cy) - (hh - rad);
        float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
        float out = (ox > 0 && oy > 0) ? sqrtf(ox * ox + oy * oy) : ox + oy;
        return out + fminf(fmaxf(qx, qy), 0.0f) - rad;
    }

    // Retangulo arredondado cheio (stroke <= 0) ou so o contorno de espessura stroke.
    void rrect(float x, float y, float w, float h, float rad, Col c, int alpha = 256, float stroke = 0) {
        int ya, yb;
        if (!rows(y - 1, y + h + 1, ya, yb)) return;
        int xa, xb;
        cols(x - 1, x + w + 1, xa, xb);
        float cx = x + w * 0.5f, cy = y + h * 0.5f;
        for (int yy = ya; yy <= yb; yy++)
            for (int xx = xa; xx <= xb; xx++) {
                float d = rrDist(xx + 0.5f, yy + 0.5f, cx, cy, w * 0.5f, h * 0.5f, rad);
                int a = stroke > 0 ? cov(fabsf(d + stroke * 0.5f) - stroke * 0.5f) : cov(d);
                if (a) blend(at(xx, yy), c, (a * alpha) >> 8);
            }
    }

    static float segDist(float px, float py, float ax, float ay, float bx, float by) {
        float vx = bx - ax, vy = by - ay, wx = px - ax, wy = py - ay;
        float l2 = vx * vx + vy * vy;
        float t = l2 > 0 ? (wx * vx + wy * vy) / l2 : 0;
        t = clampf(t, 0, 1);
        float dx = wx - t * vx, dy = wy - t * vy;
        return sqrtf(dx * dx + dy * dy);
    }

    // Linha quebrada com pontas redondas, uma unica mistura por pixel.
    void polyline(const float* xs, const float* ys, int n, float width, Col c, int alpha = 256) {
        if (n < 2) return;
        float l = xs[0], r = xs[0], t = ys[0], b = ys[0];
        for (int i = 1; i < n; i++) {
            l = fminf(l, xs[i]); r = fmaxf(r, xs[i]); t = fminf(t, ys[i]); b = fmaxf(b, ys[i]);
        }
        float hw = width * 0.5f;
        int ya, yb;
        if (!rows(t - hw - 1, b + hw + 1, ya, yb)) return;
        int xa, xb;
        cols(l - hw - 1, r + hw + 1, xa, xb);
        for (int y = ya; y <= yb; y++)
            for (int x = xa; x <= xb; x++) {
                float pxf = x + 0.5f, pyf = y + 0.5f, d = 1e9f;
                for (int i = 0; i + 1 < n; i++) d = fminf(d, segDist(pxf, pyf, xs[i], ys[i], xs[i + 1], ys[i + 1]));
                int a = cov(d - hw);
                if (a) blend(at(x, y), c, (a * alpha) >> 8);
            }
    }
    void line(float ax, float ay, float bx, float by, float width, Col c, int alpha = 256) {
        float xs[2] = {ax, bx}, ys[2] = {ay, by};
        polyline(xs, ys, 2, width, c, alpha);
    }

    // Poligono convexo.
    void poly(const float* xs, const float* ys, int n, Col c, int alpha = 256) {
        float area = 0, l = xs[0], r = xs[0], t = ys[0], b = ys[0];
        for (int i = 0; i < n; i++) {
            int j = (i + 1) % n;
            area += xs[i] * ys[j] - xs[j] * ys[i];
            l = fminf(l, xs[i]); r = fmaxf(r, xs[i]); t = fminf(t, ys[i]); b = fmaxf(b, ys[i]);
        }
        float sgn = area >= 0 ? 1.0f : -1.0f;
        int ya, yb;
        if (!rows(t - 1, b + 1, ya, yb)) return;
        int xa, xb;
        cols(l - 1, r + 1, xa, xb);
        for (int y = ya; y <= yb; y++)
            for (int x = xa; x <= xb; x++) {
                float pxf = x + 0.5f, pyf = y + 0.5f, d = -1e9f;
                for (int i = 0; i < n; i++) {
                    int j = (i + 1) % n;
                    float ex = xs[j] - xs[i], ey = ys[j] - ys[i], len = sqrtf(ex * ex + ey * ey);
                    if (len < 1e-4f) continue;
                    float cr = (ex * (pyf - ys[i]) - ey * (pxf - xs[i])) / len;
                    d = fmaxf(d, -cr * sgn);
                }
                int a = cov(d);
                if (a) blend(at(x, y), c, (a * alpha) >> 8);
            }
    }
    void tri(float ax, float ay, float bx, float by, float cx, float cy, Col c, int alpha = 256) {
        float xs[3] = {ax, bx, cx}, ys[3] = {ay, by, cy};
        poly(xs, ys, 3, c, alpha);
    }

    // Forma qualquer por teste "dentro?" com 4x4 amostras por pixel (formas pequenas).
    template <typename F>
    void shape(float l, float t, float r, float b, Col c, int alpha, F inside) {
        int ya, yb;
        if (!rows(t, b, ya, yb)) return;
        int xa, xb;
        cols(l, r, xa, xb);
        for (int y = ya; y <= yb; y++)
            for (int x = xa; x <= xb; x++) {
                int n = 0;
                for (int j = 0; j < 4; j++)
                    for (int i = 0; i < 4; i++)
                        if (inside(x + (i + 0.5f) * 0.25f, y + (j + 0.5f) * 0.25f)) n++;
                if (n) blend(at(x, y), c, (n * 16 * alpha) >> 8);
            }
    }

    // Texto UTF-8 com a caneta em x e a linha de base em baseY. Retorna o x final.
    float text(const CatFont& f, float x, int baseY, const char* s, const char* end, Col c, int alpha = 256) {
        while (*s && (!end || s < end)) {
            const CatGlyph* g = glyphOrQ(f, nextCp(s));
            if (!g) continue;
            int gx = (int)lroundf(x) + g->dx, gy = baseY + g->dy;
            if (g->w && gy < y1 && gy + g->h > y0) {
                for (int yy = 0; yy < g->h; yy++) {
                    int Y = gy + yy;
                    if (Y < y0 || Y >= y1) continue;
                    for (int xx = 0; xx < g->w; xx++) {
                        int X = gx + xx;
                        if (X < 0 || X >= SW) continue;
                        int i = yy * g->w + xx;
                        uint8_t byte = f.bits[g->off + (i >> 1)];
                        int a4 = (i & 1) ? (byte & 15) : (byte >> 4);
                        if (a4) blend(at(X, Y), c, (a4 * 17 * alpha) >> 8);
                    }
                }
            }
            x += g->adv4 * 0.25f;
        }
        return x;
    }

    // Escurece a faixa inteira (Biruta dormindo).
    void dim(int num, int den) {
        int n = (y1 - y0) * SW;
        for (int i = 0; i < n; i++) {
            Col o = unpack(px[i]);
            px[i] = pack(o.r * num / den, o.g * num / den, o.b * num / den);
        }
    }
};

// Geometria dos olhos (CydBirutaArt.h). outer: lado de fora do rosto (-1 esquerda).
// O "olho apagado" (lid) muda com o fundo: biruta::LID_L/LID_R[fundo].
struct EyeGeo {
    float cx, cy, rx, ry;
    const uint16_t* const* lid;
    int lx, ly, lw, lh;
    int outer;
};
static const EyeGeo EYES[2] = {
    {biruta::EYE_L_CX, biruta::EYE_L_CY, biruta::EYE_L_RX, biruta::EYE_L_RY, biruta::LID_L,
     biruta::LID_L_X, biruta::LID_L_Y, biruta::LID_L_W, biruta::LID_L_H, -1},
    {biruta::EYE_R_CX, biruta::EYE_R_CY, biruta::EYE_R_RX, biruta::EYE_R_RY, biruta::LID_R,
     biruta::LID_R_X, biruta::LID_R_Y, biruta::LID_R_W, biruta::LID_R_H, +1},
};

constexpr Col LASH = {44, 26, 20};
constexpr Col WHITE = {255, 255, 255};
constexpr Col CLOCK_INK = {238, 243, 255};
constexpr Col SPARK = {255, 236, 168};
constexpr Col HEART_ON = {255, 84, 118};
constexpr Col HEART_OFF = {66, 74, 96};
constexpr Col BUBBLE = {250, 248, 252};
constexpr Col BUBBLE_INK = {32, 36, 58};

enum class EyeMode : uint8_t { OPEN, HAPPY, CALM, CROSS };
// Rosto desenhado inteiro (arte de expressao) em vez dos olhos animados.
enum class FaceArt : uint8_t { NONE, HAPPY, ANGRY, SLEEP, SURPRISE };
// Boca: ART e a do rosto que esta na tela (aberta na arte normal e na muito feliz,
// emburrada na brava); SMILE e HALF sao as artes de boca fechada e meio aberta.
enum class Mouth : uint8_t { ART, SMILE, HALF };

// Tudo o que um quadro precisa, calculado uma vez e usado em cada faixa.
struct Frame {
    int art = biruta::ART_NOITE;  // fundo pela hora e pelo clima
    bool rain = false;               // chuva animada por cima do fundo
    EyeMode eyes = EyeMode::OPEN;
    float lid = 0;        // 0 aberto .. 1 fechado
    float tilt = 0;       // >0: canto de fora mais baixo (triste); <0: de dentro (bravo)
    int lookX = 0, lookY = 0;
    FaceArt face = FaceArt::NONE;
    Mouth mouth = Mouth::ART;
    bool sleeping = false;
    int hearts = 5;       // coracoes cheios (bateria social)
    bool lastHeartPulse = false;
    // balao de fala
    int lineCount = 0;
    const char* lineStart[3];
    const char* lineEnd[3];
    int bubbleTop = 0;
};

}  // namespace cydcat

class CydCat {
public:
    struct Extras {
        uint8_t accentR = 0, accentG = 200, accentB = 210;  // cor escolhida em COR (botao de menu)
        const char* focusClock = nullptr;                   // tempo do Pomodoro, ou nullptr
        int forceArt = -1;                                  // "@ART n" (teste): cenario fixo; -1 = pela hora/clima
        bool surprised = false;                             // a IA parou esperando voce: Biruta surpresa, com "!"
    };

    // A tela inicial do tema GATINHO e desenhada aqui; notificacoes nao.
    static bool handles(const FaceState& s) { return s.theme == Theme::CAT && !s.isNotification; }

    // Desenha a tela inteira. buf: memoria para 320 x bandH pixels. push(y, h, px)
    // recebe cada faixa pronta (RGB565 na ordem do host).
    template <typename Push>
    void render(const FaceState& s, const Extras& ex, uint16_t* buf, int bandH, Push push) {
        using namespace cydcat;
        Frame f;
        plan(s, f);
        if (ex.forceArt >= 0 && ex.forceArt < biruta::ART_COUNT) {
            f.art = ex.forceArt;
            f.rain = f.art == biruta::ART_CHUVA || f.art == biruta::ART_NOITE_CHUVA;
        }
        // o toque ("Hihi!") passa na frente por uns segundos
        if (ex.surprised && s.expression != Expression::HAPPY) {
            f.face = FaceArt::SURPRISE;
            f.mouth = Mouth::ART;
            f.sleeping = false;
        }
        for (int y = 0; y < SH; y += bandH) {
            int h = (y + bandH <= SH) ? bandH : SH - y;
            Painter p{buf, y, y + h};
            memcpy(buf, biruta::BG[f.art] + y * SW, (size_t)SW * h * 2);
            drawScene(p, s, f);
            if (f.sleeping) p.dim(3, 5);
            drawTopBar(p, s);
            drawBottomBar(p, s, f, ex);
            drawBubble(p, f);
            push(y, h, buf);
        }
    }

private:
    // --- decisoes do quadro ----------------------------------------------------
    static void plan(const FaceState& s, cydcat::Frame& f) {
        using namespace cydcat;
        unsigned long now = s.nowMs;
        f.art = artFor(s);
        f.rain = f.art == biruta::ART_CHUVA || f.art == biruta::ART_NOITE_CHUVA;
        f.lookX = (int)lroundf(clampf(s.lookOffsetX * 3.5f / 24.0f, -3.5f, 3.5f));
        f.lookY = (int)lroundf(clampf(s.lookOffsetY * 2.5f / 16.0f, -2.5f, 2.5f));
        float blink = clampf(s.blinkAmount, 0, 1);
        f.lid = blink;
        switch (s.expression) {
            case Expression::HAPPY: case Expression::ACHIEVEMENT:  // HAPPY: o "Hihi!" do toque
                f.face = FaceArt::HAPPY;
                break;
            case Expression::FINISHED: case Expression::BYE:
                f.eyes = EyeMode::HAPPY;
                break;
            case Expression::SLEEPING:  // arte "Biruta dormindo" (sem o Zzz dela: o firmware anima os seus)
                f.face = FaceArt::SLEEP; f.eyes = EyeMode::CALM; f.sleeping = true;
                break;
            case Expression::SLEEPY:
                f.lid = fmaxf(blink, 0.52f + 0.08f * sinf(now * 0.0021f)); f.mouth = Mouth::SMILE;
                break;
            case Expression::SAD:
                f.lid = fmaxf(blink, 0.30f); f.tilt = 0.55f; f.mouth = Mouth::SMILE;
                break;
            case Expression::ANGRY:
                f.face = FaceArt::ANGRY;
                break;
            case Expression::FAILED:
                f.eyes = EyeMode::CROSS; f.mouth = Mouth::SMILE;
                break;
            case Expression::SWEATING:
                f.lid = fmaxf(blink, 0.14f); f.mouth = Mouth::SMILE;
                break;
            case Expression::THINKING:
                f.lookX = 2; f.lookY = -3; f.mouth = Mouth::SMILE;
                break;
            case Expression::READING: {
                // varre a "linha" devagar e volta rapido (como o READING normal)
                unsigned long t = now % 1780;
                float k = t < 1600 ? t / 1600.0f : 1 - (t - 1600) / 180.0f;
                f.lookX = (int)lroundf(-3 + 6 * k); f.lookY = 2; f.mouth = Mouth::SMILE;
                break;
            }
            case Expression::BUILDING: case Expression::MEETING: case Expression::COFFEE:
            case Expression::EMAIL: case Expression::REPORT:
                f.mouth = Mouth::SMILE;
                break;
            default:
                break;
        }
        // Fala: enquanto o texto ainda esta sendo digitado, a boca passa por fechada,
        // meio aberta e aberta (as tres artes), num ritmo de silabas. Brava fala
        // emburrada, sem abrir a boca.
        bool hasMsg = s.message && s.message[0];
        if (hasMsg && f.eyes != EyeMode::CALM && f.face != FaceArt::ANGRY) {
            size_t chars = 0;
            for (const char* q = s.message; *q;) { nextCp(q); chars++; }
            unsigned long typed = (now - s.messageTypingStartedMs) / TYPING_CHAR_INTERVAL_MS;
            if (typed <= chars + 1) {
                float k = fabsf(sinf(now * 0.0150f)) * (0.55f + 0.45f * fabsf(sinf(now * 0.0047f + 1.3f)));
                f.mouth = k < 0.28f ? Mouth::SMILE : k < 0.62f ? Mouth::HALF : Mouth::ART;
            }
        }
        f.hearts = heartsFor(s.timeText, f.lastHeartPulse);
        if (hasMsg) layoutBubble(s.message, f);
    }

    // Bateria social: 5 coracoes de manha que vao ficando cinza ao longo do dia,
    // nas mesmas horas do humor (Personality: 7h animado, 16h fim de dia, 22h cansado).
    static int heartsFor(const char* timeText, bool& pulse) {
        pulse = false;
        if (!timeText || !timeText[0]) return 5;
        int hour = atoi(timeText);
        if (hour >= 22 || hour < 7) { pulse = true; return 1; }
        if (hour >= 19) return 2;
        if (hour >= 16) return 3;
        if (hour >= 12) return 4;
        return 5;
    }

    // Fundo: de dia sol ou chuva; a noite (18h-6h, como o icone do clima) ceu
    // estrelado ou noite de chuva. Sem clima, so a hora; sem hora, dia.
    static int artFor(const FaceState& s) {
        int hour = (s.timeText && s.timeText[0]) ? atoi(s.timeText) : 12;
        bool night = hour >= 18 || hour < 6;
        bool rain = s.hasWeather && (s.weatherCondition == WeatherCondition::RAIN || s.weatherCondition == WeatherCondition::STORM);
        if (night) return rain ? biruta::ART_NOITE_CHUVA : biruta::ART_NOITE;
        return rain ? biruta::ART_CHUVA : biruta::ART_SOL;
    }

    static constexpr float BUBBLE_TEXT_W = 278;
    static constexpr int BUBBLE_X = 10, BUBBLE_W = 300, BUBBLE_BOTTOM = 203, LINE_H = 17;

    // Quebra o texto em linhas pela largura real das letras; mostra as 3 ultimas
    // (o texto cresce para cima e rola, como a caixa de mensagem normal).
    static void layoutBubble(const char* msg, cydcat::Frame& f) {
        using namespace cydcat;
        const int MAXL = 12;
        const char* st[MAXL];
        const char* en[MAXL];
        int n = 0;
        const char* p = msg;
        while (*p && n < MAXL) {
            while (*p == ' ') p++;
            if (!*p) break;
            const char* start = p;
            const char* q = p;
            const char* lastSpace = nullptr;
            const char* end = nullptr;
            const char* next = nullptr;
            float w = 0;
            while (*q) {
                const char* before = q;
                uint32_t cp = nextCp(q);
                if (cp == '\n') { end = before; next = q; break; }
                const CatGlyph* g = glyphOrQ(biruta::FONT_TEXT, cp);
                float adv = g ? g->adv4 * 0.25f : 0;
                if (w + adv > BUBBLE_TEXT_W && before > start) {
                    if (lastSpace) { end = lastSpace; next = lastSpace + 1; }
                    else { end = before; next = before; }
                    break;
                }
                if (cp == ' ') lastSpace = before;
                w += adv;
            }
            if (!end) { end = q; next = q; }
            st[n] = start; en[n] = end; n++;
            p = next;
        }
        int first = n > 3 ? n - 3 : 0;
        f.lineCount = n - first;
        for (int i = 0; i < f.lineCount; i++) { f.lineStart[i] = st[first + i]; f.lineEnd[i] = en[first + i]; }
        f.bubbleTop = BUBBLE_BOTTOM - (28 + (f.lineCount - 1) * LINE_H);
    }

    // --- cena (a gata e o que acontece em volta dela) ---------------------------
    static void drawScene(cydcat::Painter& p, const FaceState& s, const cydcat::Frame& f) {
        using namespace cydcat;
        using namespace biruta;
        // Remendos primeiro (sao retangulos com o fundo junto); a chuva vem por cima.
        if (f.face == FaceArt::HAPPY) blit(p, FACE_HAPPY[f.art], FACE_HAPPY_X, FACE_HAPPY_Y, FACE_HAPPY_W, FACE_HAPPY_H);
        if (f.face == FaceArt::ANGRY) blit(p, FACE_ANGRY[f.art], FACE_ANGRY_X, FACE_ANGRY_Y, FACE_ANGRY_W, FACE_ANGRY_H);
        if (f.face == FaceArt::SLEEP) blit(p, FACE_SLEEP[f.art], FACE_SLEEP_X, FACE_SLEEP_Y, FACE_SLEEP_W, FACE_SLEEP_H);
        if (f.face == FaceArt::SURPRISE) blit(p, FACE_SURPRISE[f.art], FACE_SURPRISE_X, FACE_SURPRISE_Y, FACE_SURPRISE_W, FACE_SURPRISE_H);
        if (f.mouth == Mouth::SMILE) blit(p, MOUTH_SMILE[f.art], MOUTH_SMILE_X, MOUTH_SMILE_Y, MOUTH_SMILE_W, MOUTH_SMILE_H);
        if (f.mouth == Mouth::HALF) blit(p, MOUTH_HALF[f.art], MOUTH_HALF_X, MOUTH_HALF_Y, MOUTH_HALF_W, MOUTH_HALF_H);
        if (f.rain) drawRain(p, s.nowMs, f.art == ART_NOITE_CHUVA);
        if (f.face == FaceArt::NONE)
            for (int e = 0; e < 2; e++) drawEye(p, EYES[e], f, s.nowMs);
        if (f.art == ART_NOITE && f.face != FaceArt::ANGRY && f.face != FaceArt::SURPRISE) drawSparkles(p, s.nowMs);  // brava e surpresa: sem brilhinhos
        if (f.face != FaceArt::SURPRISE) drawActivity(p, s, f);  // surpresa: os sinais ja estao na arte
    }

    // Copia um remendo da arte (w x h em x0, y0) para a faixa que esta sendo desenhada.
    static void blit(cydcat::Painter& p, const uint16_t* src, int x0, int y0, int w, int h) {
        for (int y = y0; y < y0 + h; y++) {
            if (y < p.y0 || y >= p.y1) continue;
            memcpy(&p.at(x0, y), src + (y - y0) * w, (size_t)w * 2);
        }
    }

    // Chuva caindo na frente do cenario (nunca por cima da gata: CAT_L/CAT_R da arte
    // dizem onde ela esta em cada linha). Riscos finos, inclinados como os da arte,
    // mais fortes na ponta de baixo.
    static void drawRain(cydcat::Painter& p, unsigned long now, bool night) {
        using namespace cydcat;
        const Col ink = night ? Col{176, 196, 232} : Col{232, 240, 252};
        const int peak = night ? 120 : 140;
        const float slope = -0.24f;  // x anda isso por pixel de queda
        for (int i = 0; i < 30; i++) {
            uint32_t h = (uint32_t)(i + 1) * 2654435761u;
            float speed = 0.24f + (h >> 24) * (0.14f / 255.0f);      // px por ms
            float len = 9.0f + ((h >> 16) & 255) * (7.0f / 255.0f);
            float span = SH + len + 40;
            float y1 = fmodf(((h >> 4) & 1023) + (float)(now % 600000UL) * speed, span) - 20;   // ponta de baixo
            float x1 = fmodf(((h >> 8) & 511) * 0.75f + 40 + y1 * slope + 400, 400) - 40;
            float x0 = x1 - slope * len, y0 = y1 - len;
            if (y1 + 2 < p.y0 || y0 - 2 >= p.y1) continue;
            int ya, yb;
            if (!p.rows(y0 - 1, y1 + 1, ya, yb)) continue;
            for (int y = ya; y <= yb; y++) {
                int cl = biruta::CAT_L[y], cr = biruta::CAT_R[y];
                int xa, xb;
                p.cols(fminf(x0, x1) - 1.5f, fmaxf(x0, x1) + 1.5f, xa, xb);
                for (int x = xa; x <= xb; x++) {
                    if (x >= cl && x <= cr) continue;
                    float px = x + 0.5f, py = y + 0.5f;
                    float vx = x1 - x0, vy = y1 - y0, t = clampf(((px - x0) * vx + (py - y0) * vy) / (vx * vx + vy * vy), 0, 1);
                    float dx = px - (x0 + t * vx), dy = py - (y0 + t * vy);
                    int a = cov(sqrtf(dx * dx + dy * dy) - 0.55f);
                    if (a) blend(p.at(x, y), ink, (a * (int)(peak * (0.25f + 0.75f * t))) >> 8);
                }
            }
        }
    }

    static void drawEye(cydcat::Painter& p, const cydcat::EyeGeo& e, const cydcat::Frame& f, unsigned long now) {
        using namespace cydcat;
        const uint16_t* lid = e.lid[f.art];
        if (f.eyes == EyeMode::OPEN && (f.lookX || f.lookY)) shiftIris(p, e, f.lookX, f.lookY, biruta::BG[f.art]);
        if (f.eyes == EyeMode::OPEN) {
            if (f.lid > 0.02f) drawLid(p, e, lid, f.lid, f.tilt, true);
            return;
        }
        drawLid(p, e, lid, 1.0f, 0, false);
        if (f.eyes == EyeMode::HAPPY) {
            float xs[13], ys[13];
            for (int i = 0; i <= 12; i++) {
                float u = -1 + i / 6.0f;
                xs[i] = e.cx + u * e.rx * 0.92f;
                ys[i] = e.cy + e.ry * 0.32f - e.ry * 0.62f * (1 - u * u);
            }
            p.polyline(xs, ys, 13, 3.0f, LASH);
        } else if (f.eyes == EyeMode::CALM) {
            float xs[13], ys[13];
            for (int i = 0; i <= 12; i++) {
                float u = -1 + i / 6.0f;
                xs[i] = e.cx + u * (e.rx + 1.5f);
                ys[i] = e.cy + e.ry * 0.08f + e.ry * 0.34f * (1 - u * u);
            }
            p.polyline(xs, ys, 13, 2.6f, LASH);
            float ox = e.cx + e.outer * (e.rx + 1.5f), oy = e.cy + e.ry * 0.08f;
            p.line(ox, oy, ox + e.outer * 3.5f, oy - e.ry * 0.28f, 2.2f, LASH);
        } else {  // CROSS
            float k = 0.5f;
            p.line(e.cx - e.rx * k, e.cy - e.ry * k, e.cx + e.rx * k, e.cy + e.ry * k, 3.2f, LASH);
            p.line(e.cx - e.rx * k, e.cy + e.ry * k, e.cx + e.rx * k, e.cy - e.ry * k, 3.2f, LASH);
        }
        (void)now;
    }

    // Olhar em volta: o miolo do olho (iris, pupila, brilhos) desliza dentro do
    // contorno; o que sobra na borda repete a cor da borda.
    static void shiftIris(cydcat::Painter& p, const cydcat::EyeGeo& e, int dx, int dy, const uint16_t* bg) {
        using namespace cydcat;
        float rx = e.rx - 0.5f, ry = e.ry - 0.5f, sx0 = rx - 0.9f, sy0 = ry - 0.9f;
        int ya, yb;
        if (!p.rows(e.cy - ry, e.cy + ry, ya, yb)) return;
        int xa, xb;
        p.cols(e.cx - rx, e.cx + rx, xa, xb);
        for (int y = ya; y <= yb; y++)
            for (int x = xa; x <= xb; x++) {
                float u = (x + 0.5f - e.cx) / rx, v = (y + 0.5f - e.cy) / ry;
                if (u * u + v * v > 1) continue;
                float sx = x + 0.5f - dx - e.cx, sy = y + 0.5f - dy - e.cy;
                float k = (sx / sx0) * (sx / sx0) + (sy / sy0) * (sy / sy0);
                if (k > 1) { float m = 1.0f / sqrtf(k); sx *= m; sy *= m; }
                int X = (int)floorf(e.cx + sx), Y = (int)floorf(e.cy + sy);
                p.at(x, y) = bg[Y * SW + X];
            }
    }

    // Palpebra descendo: o "olho apagado" (pelo) cobre o olho de cima ate a borda
    // da palpebra, que e curva e pode inclinar (triste/bravo).
    static float lidEdge(const cydcat::EyeGeo& e, float x, float t, float tilt) {
        float erx = e.rx + 4.5f, ery = e.ry + 4.5f, H = 2 * ery, u = (x - e.cx) / erx;
        return e.cy - ery + t * (H + 0.35f * H * (1 - u * u)) + tilt * (e.outer * u) * ery;
    }
    static void drawLid(cydcat::Painter& p, const cydcat::EyeGeo& e, const uint16_t* lid, float t, float tilt, bool lash) {
        using namespace cydcat;
        float erx = e.rx + 4.5f, ery = e.ry + 4.5f;
        int ya, yb;
        if (!p.rows(e.cy - ery - 1, e.cy + ery + 1, ya, yb)) return;
        int xa, xb;
        p.cols(e.cx - erx - 1, e.cx + erx + 1, xa, xb);
        for (int y = ya; y <= yb; y++) {
            if (y < e.ly || y >= e.ly + e.lh) continue;
            for (int x = xa; x <= xb; x++) {
                if (x < e.lx || x >= e.lx + e.lw) continue;
                float pxf = x + 0.5f, pyf = y + 0.5f;
                int mc = cov(Painter::ellipseDist(pxf - e.cx, pyf - e.cy, erx - 0.8f, ery - 0.8f) / 1.2f);
                if (!mc) continue;
                int lc = t >= 0.999f ? 256 : cov(pyf - lidEdge(e, pxf, t, tilt));
                int a = (mc * lc) >> 8;
                if (a) blend(p.at(x, y), unpack(lid[(y - e.ly) * e.lw + (x - e.lx)]), a);
            }
        }
        if (!lash || t < 0.08f || t > 0.97f) return;
        float xs[24], ys[24];
        int n = 0;
        float lim_x = e.rx + 2.5f, lim_y = e.ry + 2.5f;
        for (int i = 0; i <= 23 && n < 24; i++) {
            float x = e.cx - erx + (2 * erx) * i / 23.0f, y = lidEdge(e, x, t, tilt);
            float u = (x - e.cx) / lim_x, v = (y - e.cy) / lim_y;
            if (u * u + v * v < 1) { xs[n] = x; ys[n] = y; n++; }
        }
        p.polyline(xs, ys, n, 2.2f, LASH);
    }

    // Brilhos de 4 pontas nos lugares da arte, cada um piscando no seu ritmo.
    static void drawSparkles(cydcat::Painter& p, unsigned long now) {
        using namespace cydcat;
        struct Sp { float x, y, r, period, phase; };
        static const Sp SPARKS[] = {
            // no ceu do cenario NOITE: longe da gata, do relogio, da lua e do poste
            {24.0f, 44.0f, 5.5f, 2600, 0.0f}, {252.0f, 66.0f, 5.0f, 3100, 1.7f},
            {304.0f, 20.0f, 4.0f, 2200, 0.6f}, {96.0f, 56.0f, 3.2f, 2800, 2.4f},
        };
        for (const Sp& sp : SPARKS) {
            float k = 0.5f + 0.5f * sinf(now * (6.2832f / sp.period) + sp.phase);
            float r = sp.r * (0.62f + 0.38f * k);
            if (sp.y + r + 4 < p.y0 || sp.y - r - 4 >= p.y1) continue;
            p.circle(sp.x, sp.y, r * 0.7f, SPARK, (int)(40 + 50 * k), r * 0.9f);
            float cx = sp.x, cy = sp.y;
            p.shape(cx - r - 1, cy - r - 1, cx + r + 1, cy + r + 1, SPARK, (int)(150 + 106 * k), [&](float x, float y) {
                float a = fabsf(x - cx) / r, b = fabsf(y - cy) / r;
                if (a * a + b * b < 0.06f) return true;
                float m = 1 - a - b;
                return m >= 0 && 4 * a * b <= m * m;
            });
        }
        struct Dot { float x, y, r, period, phase; };
        static const Dot DOTS[] = {{58.0f, 30.0f, 1.3f, 1900, 0.3f}, {228.0f, 44.0f, 1.2f, 2300, 1.1f}, {284.0f, 34.0f, 1.1f, 2100, 2.0f}};
        for (const Dot& d : DOTS) {
            float k = 0.5f + 0.5f * sinf(now * (6.2832f / d.period) + d.phase);
            p.circle(d.x, d.y, d.r, SPARK, (int)(90 + 160 * k));
        }
    }

    static void heart(cydcat::Painter& p, float cx, float cy, float w, cydcat::Col c, int alpha) {
        float r = w * 0.27f, lx = cx - w * 0.235f, rx = cx + w * 0.235f, ly = cy - w * 0.12f;
        float ax = cx - w * 0.49f, ay = cy - w * 0.04f, bx = cx + w * 0.49f, by = ay, tx = cx, ty = cy + w * 0.43f;
        p.shape(cx - w * 0.52f, cy - w * 0.42f, cx + w * 0.52f, cy + w * 0.46f, c, alpha, [&](float x, float y) {
            float dx1 = x - lx, dy1 = y - ly, dx2 = x - rx;
            if (dx1 * dx1 + dy1 * dy1 <= r * r || dx2 * dx2 + dy1 * dy1 <= r * r) return true;
            // triangulo para baixo
            float d1 = (bx - ax) * (y - ay) - (by - ay) * (x - ax);
            float d2 = (tx - bx) * (y - by) - (ty - by) * (x - bx);
            float d3 = (ax - tx) * (y - ty) - (ay - ty) * (x - tx);
            return d1 >= 0 && d2 >= 0 && d3 >= 0;
        });
    }

    static void drop(cydcat::Painter& p, float cx, float cy, float r, cydcat::Col c, int alpha) {
        p.circle(cx, cy, r, c, alpha);
        p.tri(cx - r * 0.92f, cy - r * 0.35f, cx + r * 0.92f, cy - r * 0.35f, cx, cy - r * 2.3f, c, alpha);
    }

    // Icones de atividade (canto superior direito) e efeitos por expressao.
    static void drawActivity(cydcat::Painter& p, const FaceState& s, const cydcat::Frame& f) {
        using namespace cydcat;
        unsigned long now = s.nowMs;
        const float bx = 289, by = 58;  // centro do selo do icone
        auto badge = [&]() {
            p.circle(bx, by, 15, WHITE, 26);
            p.ring(bx, by, 15, 1.2f, WHITE, 60);
        };
        switch (s.expression) {
            case Expression::MUSIC: {
                if (by + 20 < p.y0 || by - 20 >= p.y1) break;
                badge();
                float bob = 1.6f * sinf(now * 0.006f);
                float h1x = 283, h1y = 64 + bob, h2x = 295, h2y = 61 + bob;
                p.ellipse(h1x, h1y, 3.6f, 2.8f, WHITE);
                p.ellipse(h2x, h2y, 3.6f, 2.8f, WHITE);
                p.line(h1x + 3, h1y, h1x + 3, 49 + bob, 1.8f, WHITE);
                p.line(h2x + 3, h2y, h2x + 3, 46 + bob, 1.8f, WHITE);
                p.line(h1x + 3, 49 + bob, h2x + 3, 46 + bob, 3.0f, WHITE);
                break;
            }
            case Expression::WATCHING:
                if (by + 20 < p.y0 || by - 20 >= p.y1) break;
                badge();
                p.tri(284, 50, 284, 66, 298, 58, WHITE);
                break;
            case Expression::READING: {
                if (by + 20 < p.y0 || by - 20 >= p.y1) break;
                badge();
                float lx[4] = {277, 288, 288, 277}, ly[4] = {51, 54, 67, 64};
                float rx[4] = {290, 301, 301, 290}, ry[4] = {54, 51, 64, 67};
                p.poly(lx, ly, 4, WHITE);
                p.poly(rx, ry, 4, WHITE);
                break;
            }
            case Expression::PLAYING:
                if (by + 20 < p.y0 || by - 20 >= p.y1) break;
                badge();
                p.rrect(277, 51, 24, 14, 6, WHITE);
                p.rrect(281.5f, 57, 7, 2.2f, 1, Col{40, 50, 80});
                p.rrect(284, 54.5f, 2.2f, 7, 1, Col{40, 50, 80});
                p.circle(294, 56, 1.7f, Col{255, 90, 120});
                p.circle(297.5f, 59.5f, 1.7f, Col{90, 170, 255});
                break;
            case Expression::COFFEE: {
                if (by + 20 < p.y0 || by - 20 >= p.y1) break;
                badge();
                p.rrect(280, 56, 15, 12, 3, WHITE);
                p.ring(296.5f, 61, 3.2f, 1.8f, WHITE);
                for (int k = 0; k < 2; k++) {
                    float xs[6], ys[6], ph = now * 0.005f + k * 2.0f;
                    for (int i = 0; i < 6; i++) { ys[i] = 53 - i * 1.6f; xs[i] = 285 + k * 5 + 1.3f * sinf(ph + i * 0.9f); }
                    p.polyline(xs, ys, 6, 1.4f, WHITE, 170);
                }
                break;
            }
            case Expression::BUILDING: {
                if (by + 20 < p.y0 || by - 20 >= p.y1) break;
                badge();
                float a = -1.5708f + 0.55f * sinf(now * 0.012f);
                float px0 = 284, py0 = 67, hx = px0 + 15 * cosf(a), hy = py0 + 15 * sinf(a);
                p.line(px0, py0, hx, hy, 2.4f, WHITE);
                float nx = -sinf(a), ny = cosf(a);
                p.line(hx - nx * 5, hy - ny * 5, hx + nx * 5, hy + ny * 5, 5.0f, WHITE);
                break;
            }
            case Expression::MEETING:
                if (by + 20 < p.y0 || by - 20 >= p.y1) break;
                badge();
                p.rrect(278, 52, 15, 12, 3, WHITE);
                p.tri(294, 58, 301, 53, 301, 63, WHITE);
                break;
            case Expression::THINKING: {
                float k = 0.5f + 0.5f * sinf(now * 0.004f);
                p.circle(229, 66, 2.2f, WHITE, (int)(150 + 80 * k));
                p.circle(237, 56, 3.2f, WHITE, (int)(150 + 80 * k));
                p.circle(249, 44, 5.0f, WHITE, (int)(150 + 80 * k));
                break;
            }
            case Expression::SLEEPING:
                for (int i = 0; i < 3; i++) {
                    float t = fmodf(now / 2400.0f + i / 3.0f, 1.0f);
                    float x = 230 + 14 * t + 3 * sinf(t * 6.0f), y = 74 - 34 * t;
                    int a = (int)(255 * (t < 0.2f ? t / 0.2f : (1 - t) / 0.8f));
                    p.text(biruta::FONT_TEXT, x, (int)y, i == 1 ? "Z" : "z", nullptr, WHITE, a);
                }
                break;
            case Expression::SAD: {
                float t = fmodf(now / 1700.0f, 1.0f);
                const EyeGeo& e = EYES[0];
                float y = e.cy + e.ry + 2 + 16 * t;
                int a = (int)(230 * (t < 0.15f ? t / 0.15f : (1 - t) / 0.85f));
                drop(p, e.cx - e.rx * 0.45f, y, 2.4f, Col{150, 205, 255}, a);
                break;
            }
            case Expression::SWEATING: {
                float t = fmodf(now / 1500.0f, 1.0f);
                drop(p, 233, 66 + 12 * t, 3.0f, Col{150, 205, 255}, (int)(230 * (1 - t * 0.7f)));
                break;
            }
            default:
                break;
        }
        // Feliz: coracoezinhos subindo dos lados da cabeca.
        if (f.eyes == EyeMode::HAPPY || f.face == FaceArt::HAPPY) {
            for (int i = 0; i < 2; i++) {
                float t = fmodf(now / 2200.0f + i * 0.5f, 1.0f);
                float x = (i ? 240.0f : 80.0f) + 4 * sinf(t * 7.0f), y = 92 - 40 * t;
                int a = (int)(240 * (t < 0.2f ? t / 0.2f : (1 - t) / 0.8f));
                if (y + 10 < p.y0 || y - 10 >= p.y1) continue;
                heart(p, x, y, 10, HEART_ON, a);
            }
        }
    }

    // --- topo: clima a esquerda, relogio grande no centro --------------------------
    static void drawCloud(cydcat::Painter& p, float cx, float cy, float s, cydcat::Col c) {
        p.circle(cx - 0.26f * s, cy + 0.06f * s, 0.21f * s, c);
        p.circle(cx + 0.04f * s, cy - 0.10f * s, 0.30f * s, c);
        p.circle(cx + 0.32f * s, cy + 0.08f * s, 0.19f * s, c);
        p.rrect(cx - 0.47f * s, cy + 0.02f * s, 0.98f * s, 0.25f * s, 0.12f * s, c);
    }
    static void drawWeatherIcon(cydcat::Painter& p, WeatherCondition cond, bool night) {
        using namespace cydcat;
        const float cx = 20, cy = 16, s = 22;
        Col cloud{232, 240, 252}, grayCloud{186, 198, 216};
        switch (cond) {
            case WeatherCondition::CLEAR:
                if (night) {
                    // lua crescente: disco menos outro disco deslocado
                    float r = 7.0f;
                    p.shape(cx - r - 1, cy - r - 1, cx + r + 1, cy + r + 1, Col{250, 232, 168}, 256, [&](float x, float y) {
                        float dx = x - cx, dy = y - cy, ex = x - (cx + 4.0f), ey = y - (cy - 3.0f);
                        return dx * dx + dy * dy <= r * r && ex * ex + ey * ey > 5.8f * 5.8f;
                    });
                } else {
                    Col sun{255, 206, 84};
                    p.circle(cx, cy, 5.6f, sun);
                    for (int i = 0; i < 8; i++) {
                        float a = i * 0.7854f;
                        p.line(cx + 8.0f * cosf(a), cy + 8.0f * sinf(a), cx + 10.5f * cosf(a), cy + 10.5f * sinf(a), 1.8f, sun);
                    }
                }
                break;
            case WeatherCondition::CLOUDY:
                drawCloud(p, cx, cy, s, cloud);
                break;
            case WeatherCondition::RAIN:
                drawCloud(p, cx, cy - 3, s, grayCloud);
                for (int i = 0; i < 3; i++) p.line(cx - 6 + i * 6, cy + 6, cx - 8 + i * 6, cy + 10, 1.8f, Col{120, 190, 255});
                break;
            case WeatherCondition::STORM:
                drawCloud(p, cx, cy - 3, s, grayCloud);
                p.tri(cx + 1, cy + 3, cx - 4, cy + 9, cx, cy + 9, Col{255, 214, 80});
                p.tri(cx - 1, cy + 8, cx + 4, cy + 8, cx - 3, cy + 14, Col{255, 214, 80});
                break;
            case WeatherCondition::SNOW:
                drawCloud(p, cx, cy - 3, s, cloud);
                for (int i = 0; i < 3; i++) p.circle(cx - 6 + i * 6, cy + 8 + (i & 1) * 2, 1.4f, WHITE);
                break;
            case WeatherCondition::FOG:
                for (int i = 0; i < 3; i++) p.rrect(cx - 10 + (i & 1) * 3, cy - 6 + i * 5, 18, 2.6f, 1.3f, cloud);
                break;
        }
    }
    static void drawTopBar(cydcat::Painter& p, const FaceState& s) {
        using namespace cydcat;
        if (p.y0 > 40) return;
        if (s.hasWeather) {
            int hour = (s.timeText && s.timeText[0]) ? atoi(s.timeText) : 12;
            drawWeatherIcon(p, s.weatherCondition, hour >= 18 || hour < 6);
            char buf[12];
            snprintf(buf, sizeof(buf), "%d\xC2\xB0" "C", s.weatherTempC);
            softShadow(p, biruta::FONT_MID, 36, 23, buf, 34);
            p.text(biruta::FONT_MID, 37, 24, buf, nullptr, Col{0, 0, 0}, 70);
            p.text(biruta::FONT_MID, 36, 23, buf, nullptr, CLOCK_INK);
        }
        if (s.timeText && s.timeText[0]) {
            float w = textWidth(biruta::FONT_BIG, s.timeText);
            float x = 160 - w * 0.5f;
            // contorno escuro suave: o relogio fica legivel ate sobre o sol do fundo de dia
            softShadow(p, biruta::FONT_BIG, x, 33, s.timeText, 42);
            p.text(biruta::FONT_BIG, x + 1, 34, s.timeText, nullptr, Col{0, 0, 0}, 80);
            p.text(biruta::FONT_BIG, x, 33, s.timeText, nullptr, CLOCK_INK);
        }
    }
    static void softShadow(cydcat::Painter& p, const cydcat::CatFont& font, float x, int base, const char* s, int alpha) {
        static const int8_t O[8][2] = {{-2, 0}, {2, 0}, {0, -2}, {0, 2}, {-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
        for (const auto& o : O) p.text(font, x + o[0], base + o[1], s, nullptr, cydcat::Col{12, 16, 30}, alpha);
    }

    // --- base: Pomodoro, botao de menu, coracoes ---------------------------------
    static void drawBottomBar(cydcat::Painter& p, const FaceState& s, const cydcat::Frame& f, const Extras& ex) {
        using namespace cydcat;
        if (p.y1 <= 205) return;
        Col acc{ex.accentR, ex.accentG, ex.accentB};
        // Botao de menu: pilula de vidro com uma grade 2x2 (na cor de COR).
        p.rrect(133, 212, 54, 22, 11, acc, 52);
        p.rrect(133, 212, 54, 22, 11, acc, 190, 1.3f);
        for (int i = 0; i < 4; i++) {
            float x = 160 + ((i & 1) ? 1.6f : -7.1f), y = 223 + ((i & 2) ? 1.6f : -7.1f);
            if (i == 1) p.circle(x + 2.75f, y + 2.75f, 2.9f, acc);
            else p.rrect(x, y, 5.5f, 5.5f, 1.6f, acc);
        }
        // Bateria social: 5 coracoes; os que faltam ficam cinza.
        for (int i = 0; i < 5; i++) {
            float x = 226 + i * 19, y = 223;
            bool on = i < f.hearts;
            if (on && f.lastHeartPulse) {
                float k = 0.5f + 0.5f * sinf(s.nowMs * 0.004f);
                heart(p, x, y, 15, HEART_OFF, 256);
                heart(p, x, y, 13.5f + 1.5f * k, HEART_ON, (int)(110 + 146 * k));
            } else {
                heart(p, x, y, 15, on ? HEART_ON : HEART_OFF, 256);
            }
            if (on) p.ellipse(x - 3.6f, y - 3.0f, 1.8f, 1.3f, WHITE, 150);
        }
        // Pomodoro em andamento: tomatinho e o tempo restante.
        if (ex.focusClock && ex.focusClock[0]) {
            p.circle(22, 224, 5.5f, Col{255, 99, 82});
            p.line(20, 218, 24, 217, 2.0f, Col{110, 200, 120});
            p.text(biruta::FONT_MID, 32, 230, ex.focusClock, nullptr, CLOCK_INK);
        }
    }

    // --- balao de fala ----------------------------------------------------------
    static void drawBubble(cydcat::Painter& p, const cydcat::Frame& f) {
        using namespace cydcat;
        if (!f.lineCount) return;
        int top = f.bubbleTop;
        if (p.y1 <= top - 8 || p.y0 > BUBBLE_BOTTOM + 3) return;
        p.rrect(BUBBLE_X + 1, top + 2, BUBBLE_W, BUBBLE_BOTTOM - top, 12, Col{0, 0, 0}, 70);
        p.rrect(BUBBLE_X, top, BUBBLE_W, BUBBLE_BOTTOM - top, 12, BUBBLE, 248);
        p.tri(152, top + 1.5f, 168, top + 1.5f, 160, top - 7, BUBBLE, 248);
        for (int i = 0; i < f.lineCount; i++) {
            int base = top + 19 + i * LINE_H;
            p.text(biruta::FONT_TEXT, BUBBLE_X + 11, base, f.lineStart[i], f.lineEnd[i], BUBBLE_INK);
        }
    }
};
