#pragma once

// Menu do tema GATINHO na CYD, em 320x240: os botoes viram pilulas de vidro (como o
// botao de menu da tela da Biruta) com orelhinhas de gato, e o texto usa a fonte
// boa (CydBirutaFont.h), com acentos.
//
// As paginas do menu continuam sendo desenhadas por CydExtras::renderMenu (e
// CydChat::render) no canvas logico 160x128, que tambem e onde o toque e medido.
// Aqui elas desenham num gravador (CydMenuRecorder: um IDisplay que so anota os
// retangulos e os textos) e o CydCatMenu redesenha a mesma pagina em alta
// resolucao, no mesmo lugar (x = 10 + lx * 15/8, y = ly * 15/8, como o present()).
// Assim os botoes continuam onde o toque espera, sem mudar nada nas paginas.
//
// Se a pagina gravada nao mudou desde o ultimo quadro, nada e redesenhado (o
// painel ja mostra a mesma coisa).

#include <Arduino.h>
#include <string.h>
#include "IDisplay.h"
#include "CydCat.h"

class CydMenuRecorder : public IDisplay {
public:
    enum Kind : uint8_t { TEXT, RRECT, RECT, FILL };
    struct Item {
        uint8_t kind, r, g, b;
        int16_t x, y, w, h;
        uint16_t text;  // inicio do texto no pool (TEXT)
        uint16_t pad;
    };
    static const int MAX_ITEMS = 128;
    static const int POOL = 2048;

    void reset() { _count = 0; _used = 0; }
    int count() const { return _count; }
    const Item& item(int i) const { return _items[i]; }
    const char* text(const Item& it) const { return _pool + it.text; }

    uint32_t hash() const {
        uint32_t h = 2166136261u;
        const uint8_t* b = reinterpret_cast<const uint8_t*>(_items);
        for (size_t i = 0; i < sizeof(Item) * (size_t)_count; i++) { h ^= b[i]; h *= 16777619u; }
        for (int i = 0; i < _used; i++) { h ^= (uint8_t)_pool[i]; h *= 16777619u; }
        return h;
    }

    int width() const override { return 160; }
    int height() const override { return 128; }
    void clear(uint8_t, uint8_t, uint8_t) override {}
    void drawPixel(int, int, uint8_t, uint8_t, uint8_t) override {}
    void drawRect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b) override { add(RECT, x, y, w, h, r, g, b, 0); }
    void fillRect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b) override { add(FILL, x, y, w, h, r, g, b, 0); }
    void drawRoundedRect(int x, int y, int w, int h, int, uint8_t r, uint8_t g, uint8_t b) override {
        add(RRECT, x, y, w, h, r, g, b, 0);
    }
    void drawText(const char* s, int x, int y, uint8_t r, uint8_t g, uint8_t b, TextFont = TextFont::LATIN) override {
        int n = (int)strlen(s);
        if (_used + n + 1 > POOL || _count >= MAX_ITEMS) return;
        memcpy(_pool + _used, s, n + 1);
        add(TEXT, x, y, 0, 0, r, g, b, _used);
        _used += n + 1;
    }
    void present() override {}

private:
    void add(Kind k, int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, int text) {
        if (_count >= MAX_ITEMS) return;
        Item& it = _items[_count++];
        memset(&it, 0, sizeof(it));
        it.kind = k; it.r = r; it.g = g; it.b = b;
        it.x = x; it.y = y; it.w = w; it.h = h;
        it.text = (uint16_t)text;
    }
    Item _items[MAX_ITEMS];
    int _count = 0;
    char _pool[POOL];
    int _used = 0;
};

class CydCatMenu {
public:
    // Redesenha a pagina gravada em rec. force: desenha mesmo sem mudanca (outra
    // tela estava no painel, ou e uma captura). Retorna false se nao desenhou.
    template <typename Push>
    bool render(const CydMenuRecorder& rec, uint8_t ar, uint8_t ag, uint8_t ab, bool force,
                uint16_t* buf, int bandH, Push push) {
        uint32_t h = rec.hash() ^ ((((uint32_t)ar << 16) | ((uint32_t)ag << 8) | ab) * 2654435761u);
        if (!force && h == _hash) return false;
        _hash = h;
        layout(rec, cydcat::Col{ar, ag, ab});
        for (int y = 0; y < cydcat::SH; y += bandH) {
            int hh = (y + bandH <= cydcat::SH) ? bandH : cydcat::SH - y;
            cydcat::Painter p{buf, y, y + hh};
            background(p);
            for (int i = 0; i < _nb; i++) drawButton(p, _btn[i]);
            if (_title >= 0) drawTitle(p);
            for (int i = 0; i < _nt; i++) drawText(p, _txt[i]);
            push(y, hh, buf);
        }
        return true;
    }

private:
    enum Style : uint8_t { ACCENT, GRAY, OFF };
    enum Mode : uint8_t { LEFT, CENTER, TABLE, BIG, TITLE, LABEL };
    struct Btn {
        int16_t lx, ly, lw, lh;  // retangulo logico (160x128)
        float l, t, r, b;        // caixa na tela
        cydcat::Col c;
        uint8_t style;
        bool ears, strong, field, key;
        int8_t lab[2];
        uint8_t nlab;
    };
    struct Txt {
        int16_t lx, ly;   // posicao logica (canto de cima da celula 6x8)
        int16_t glyphs;
        int16_t btn;      // botao onde fica (LABEL)
        uint8_t mode;
        cydcat::Col c;
        const char* s;    // texto a desenhar (original ou arrumado)
    };
    static const int MAX_BTN = 48, MAX_TXT = 96, PRETTY = 3072;
    static constexpr float EAR_H = 7.5f;

    uint32_t _hash = 0;
    Btn _btn[MAX_BTN];
    Txt _txt[MAX_TXT];
    int _nb = 0, _nt = 0, _title = -1;
    cydcat::Col _accent{0, 200, 210};
    char _pretty[PRETTY];
    int _pu = 0;

    static float SX(float lx) { return 10 + lx * 1.875f; }
    static float SY(float ly) { return ly * 1.875f; }

    // --- montagem do quadro ---------------------------------------------------------
    void layout(const CydMenuRecorder& rec, cydcat::Col accent) {
        _accent = accent;
        _nb = _nt = 0;
        _title = -1;
        _pu = 0;
        // 1) botoes (um contorno duplo, 1 px para dentro, vira botao "forte")
        for (int i = 0; i < rec.count(); i++) {
            const CydMenuRecorder::Item& it = rec.item(i);
            if (it.kind != CydMenuRecorder::RRECT && it.kind != CydMenuRecorder::RECT) continue;
            bool inner = false;
            for (int j = 0; j < _nb; j++) {
                Btn& o = _btn[j];
                if (it.x == o.lx + 1 && it.y == o.ly + 1 && it.w == o.lw - 2 && it.h == o.lh - 2) { o.strong = true; inner = true; break; }
            }
            if (inner || _nb >= MAX_BTN) continue;
            Btn& b = _btn[_nb++];
            b.lx = it.x; b.ly = it.y; b.lw = it.w; b.lh = it.h;
            b.l = SX(it.x) + 1; b.t = SY(it.y) + 1; b.r = SX(it.x + it.w) - 1; b.b = SY(it.y + it.h) - 1;
            b.c = cydcat::Col{it.r, it.g, it.b};
            b.style = (it.r == it.g && it.g == it.b) ? (it.r < 100 ? OFF : GRAY) : ACCENT;
            b.strong = false;
            b.key = (b.r - b.l) < 40;
            b.field = it.w >= 80;
            b.ears = !b.key && !b.field && (b.b - b.t) >= 28;
            b.lab[0] = b.lab[1] = -1;
            b.nlab = 0;
        }
        // 2) textos: dentro de um botao (rotulo) ou soltos
        for (int i = 0; i < rec.count() && _nt < MAX_TXT; i++) {
            const CydMenuRecorder::Item& it = rec.item(i);
            if (it.kind != CydMenuRecorder::TEXT) continue;
            const char* s = rec.text(it);
            Txt& t = _txt[_nt];
            t.lx = it.x; t.ly = it.y; t.s = s; t.btn = -1;
            t.c = cydcat::Col{it.r, it.g, it.b};
            int n = 0;
            for (const char* q = s; *q;) { cydcat::nextCp(q); n++; }
            t.glyphs = n;
            float ax = it.x + n * 3.0f, ay = it.y + 3.5f;
            for (int j = 0; j < _nb; j++) {
                Btn& b = _btn[j];
                if (b.nlab < 2 && ax >= b.lx && ax < b.lx + b.lw && ay >= b.ly && ay < b.ly + b.lh) {
                    t.btn = j; b.lab[b.nlab++] = (int8_t)_nt; break;
                }
            }
            if (t.btn >= 0) t.mode = LABEL;
            else if (_title < 0 && it.y <= 4 && it.x <= 8 && it.r == accent.r && it.g == accent.g && it.b == accent.b) { t.mode = TITLE; _title = _nt; }
            else if (it.x == 3 && _title >= 0 && !strcmp(_txt[_title].s, "IA")) t.mode = LEFT;  // registro da IA: texto como veio
            else {
                bool centered = fabsf(ax - 80) <= 2.5f && n * 6 < 150;
                bool digits = n >= 4;
                for (const char* q = s; *q && digits; q++) digits = (*q >= '0' && *q <= '9') || *q == ':';
                if (centered && digits) t.mode = BIG;
                else if (centered) t.mode = CENTER;
                else if (isTable(s)) t.mode = TABLE;
                else t.mode = LEFT;
            }
            _nt++;
        }
        // 3) rotulos e titulo sempre com caixa/acentos de gente; texto solto so nas
        //    paginas de ajustes (musica, chat e rede mostram nomes que nao sao nossos)
        bool tidy = false;
        if (_title >= 0) {
            const char* ts = _txt[_title].s;
            tidy = strncmp(ts, "MUSICA", 6) != 0 && strncmp(ts, "CHAT", 4) != 0 && strcmp(ts, "IA") != 0;
        }
        for (int i = 0; i < _nt; i++) {
            Txt& t = _txt[i];
            if (t.mode == LABEL || t.mode == TITLE || (tidy && (t.mode == LEFT || t.mode == CENTER))) {
                int room = PRETTY - _pu;
                if (room < 8) continue;
                prettify(t.s, _pretty + _pu, room);
                t.s = _pretty + _pu;
                _pu += (int)strlen(t.s) + 1;
            }
        }
    }

    // Linha de tabela (previsao do tempo): colunas alinhadas por espacos.
    static bool isTable(const char* s) {
        if (s[0] == ' ') return true;
        for (const char* q = s; q[0] && q[1] && q[2]; q++)
            if (q[0] >= '0' && q[0] <= '9' && q[1] == '/' && ((q[2] >= '0' && q[2] <= '9') || q[2] == ' ')) return true;
        return false;
    }

    // "VOLTAR" -> "Voltar", "MOLD NAO" -> "Mold não", "Memoria" -> "Memória"; siglas ficam.
    static bool up(char c) { return c >= 'A' && c <= 'Z'; }
    static bool low(char c) { return c >= 'a' && c <= 'z'; }
    static void prettify(const char* s, char* out, int cap) {
        struct Word { const char* key; const char* low; const char* cap; };
        static const Word WORDS[] = {
            {"NAO", "não", "Não"}, {"MUSICA", "música", "Música"}, {"AGUA", "água", "Água"},
            {"ESPACO", "espaço", "Espaço"}, {"SO", "só", "Só"}, {"MEDIO", "médio", "Médio"},
            {"CONEXAO", "conexão", "Conexão"}, {"MEMORIA", "memória", "Memória"},
            {"INDISPONIVEL", "indisponível", "Indisponível"}, {"CARTAO", "cartão", "Cartão"},
            {"VOCE", "você", "Você"}, {"PREVISAO", "previsão", "Previsão"},
        };
        static const char* const KEEP[] = {"CRT", "RPG", "ABC", "API", "XP"};
        int o = 0;
        bool first = true, prevHigh = false;
        auto put = [&](const char* t, int n) {
            if (o + n >= cap) n = cap - 1 - o;
            if (n > 0) { memcpy(out + o, t, n); o += n; }
        };
        while (*s) {
            if (!up(*s) && !low(*s)) { prevHigh = (uint8_t)*s >= 0x80; put(s, 1); s++; continue; }
            int n = 0;
            bool allUp = true, allLow = true;
            while (up(s[n]) || low(s[n])) { if (low(s[n])) allUp = false; else allLow = false; n++; }
            bool glued = prevHigh || (uint8_t)s[n] >= 0x80;  // pedaco de palavra com acento: nao mexe
            char key[16];
            bool fits = n < (int)sizeof(key) && !glued;
            if (fits) { for (int i = 0; i < n; i++) key[i] = s[i] & ~0x20; key[n] = '\0'; }
            const char* rep = nullptr;
            if (fits)
                for (const Word& w : WORDS)
                    if (!strcmp(key, w.key)) { rep = (allUp ? first : !allLow) ? w.cap : w.low; break; }
            bool keep = false;
            if (fits) for (const char* k : KEEP) if (!strcmp(key, k)) keep = true;
            if (rep) put(rep, (int)strlen(rep));
            else if (fits && allUp && n >= 3 && !keep) {
                char c = first ? s[0] : (char)(s[0] | 0x20);
                put(&c, 1);
                for (int i = 1; i < n; i++) { c = (char)(s[i] | 0x20); put(&c, 1); }
            } else put(s, n);
            first = false;
            prevHigh = false;
            s += n;
        }
        out[o] = '\0';
    }

    // --- desenho -----------------------------------------------------------------------
    // Fundo azul-marinho da Biruta (degrade radial), com pontilhado contra faixas.
    static void background(cydcat::Painter& p) {
        static uint16_t lr[256], lg[256], lb[256];
        static bool ready = false;
        if (!ready) {
            for (int i = 0; i < 256; i++) {
                float k = sqrtf(i / 255.0f);
                k = k * k * (3 - 2 * k);
                float r = 44 + (13 - 44) * k, g = 61 + (18 - 61) * k, b = 94 + (31 - 94) * k;
                lr[i] = (uint16_t)(r * 31 * 16 / 255); lg[i] = (uint16_t)(g * 63 * 16 / 255); lb[i] = (uint16_t)(b * 31 * 16 / 255);
            }
            ready = true;
        }
        static const uint8_t BAYER[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
        for (int y = p.y0; y < p.y1; y++) {
            float dy = y - 100.0f;
            uint16_t* row = &p.at(0, y);
            for (int x = 0; x < cydcat::SW; x++) {
                float dx = (x - 160) / 1.15f;
                int i = (int)((dx * dx + dy * dy) * (255.0f / 40000.0f));
                if (i > 255) i = 255;
                int d = BAYER[(y & 3) * 4 + (x & 3)];
                row[x] = (uint16_t)((((lr[i] + d) >> 4) << 11) | (((lg[i] + d) >> 4) << 5) | ((lb[i] + d) >> 4));
            }
        }
    }

    // Distancia com sinal a um triangulo (negativa dentro).
    static float triDist(float px, float py, const float* xs, const float* ys) {
        float d = 1e9f;
        int sgn = 0;
        bool inside = true;
        for (int i = 0; i < 3; i++) {
            int j = (i + 1) % 3;
            d = fminf(d, cydcat::Painter::segDist(px, py, xs[i], ys[i], xs[j], ys[j]));
            float c = (xs[j] - xs[i]) * (py - ys[i]) - (ys[j] - ys[i]) * (px - xs[i]);
            int s = c > 0 ? 1 : (c < 0 ? -1 : 0);
            if (s) { if (!sgn) sgn = s; else if (s != sgn) inside = false; }
        }
        return inside ? -d : d;
    }

    // Botao: pilula de vidro na cor (preenchimento leve + contorno fino), com duas
    // orelhinhas (contorno unico em volta de tudo) e o rosa de dentro da orelha.
    void drawButton(cydcat::Painter& p, const Btn& b) const {
        using namespace cydcat;
        if (b.b + 2 < p.y0 || b.t - 2 >= p.y1) return;
        float bodyT = b.t + (b.ears ? EAR_H : 0);
        float bw = b.r - b.l, bh = b.b - bodyT;
        float rad = b.key ? fminf(7, bh * 0.5f) : b.field ? fminf(9, bh * 0.5f) : fminf(16, bh * 0.5f);
        float cx = (b.l + b.r) * 0.5f, cy = (bodyT + b.b) * 0.5f, hw = bw * 0.5f, hh = bh * 0.5f;
        Col fill = b.c, stroke = b.c, inner = Col{255, 138, 162};
        int fillA = b.strong ? 72 : 52, strokeA = 190, innerA = 120;
        float sw = b.strong ? 1.8f : 1.3f;
        if (b.field) { fill = Col{8, 12, 24}; fillA = 120; strokeA = 150; }
        else if (b.style == GRAY) { fill = Col{120, 132, 160}; fillA = 44; stroke = Col{150, 160, 186}; strokeA = 170; inner = Col{150, 160, 186}; innerA = 60; }
        else if (b.style == OFF) { fill = Col{90, 98, 120}; fillA = 26; stroke = fill; strokeA = 110; innerA = 0; }
        // orelhas: ponta para fora, base na borda de cima do corpo
        float ew = clampf(bw * 0.2f, 11, 16);
        float exL[3] = {b.l + 0.3f * rad, b.l + 0.3f * rad + ew + 2, b.l + 2.6f};
        float eyL[3] = {bodyT + 0.55f * rad, bodyT + 1.5f, b.t + 0.9f};
        float exR[3], eyR[3], ixL[3], iyL[3], ixR[3], iyR[3];
        float gx = (exL[0] + exL[1] + exL[2]) / 3, gy = (eyL[0] + eyL[1] + eyL[2]) / 3;
        for (int i = 0; i < 3; i++) {
            exR[i] = b.l + b.r - exL[i]; eyR[i] = eyL[i];
            ixL[i] = exL[i] + (gx - exL[i]) * 0.45f; iyL[i] = eyL[i] + (gy - eyL[i]) * 0.45f;
            ixR[i] = b.l + b.r - ixL[i]; iyR[i] = iyL[i];
        }
        float earEdge = ew + 8;
        int ya, yb;
        if (!p.rows(b.t - 1.5f, b.b + 1.5f, ya, yb)) return;
        int xa, xb;
        Painter::cols(b.l - 1.5f, b.r + 1.5f, xa, xb);
        for (int y = ya; y <= yb; y++) {
            float py = y + 0.5f;
            bool earRow = b.ears && py < bodyT + rad;
            for (int x = xa; x <= xb; x++) {
                float px = x + 0.5f;
                float d = Painter::rrDist(px, py, cx, cy, hw, hh, rad);
                bool nearL = earRow && px < b.l + earEdge, nearR = earRow && px > b.r - earEdge;
                if (nearL) d = fminf(d, triDist(px, py, exL, eyL) - 1.0f);
                if (nearR) d = fminf(d, triDist(px, py, exR, eyR) - 1.0f);
                if (d > 1.5f) continue;
                uint16_t& dst = p.at(x, y);
                int a = cov(d);
                if (a) blend(dst, fill, (a * fillA) >> 8);
                if (innerA && (nearL || nearR) && py < bodyT + 1.5f) {
                    float di = nearL ? triDist(px, py, ixL, iyL) : triDist(px, py, ixR, iyR);
                    int ia = (cov(di) * innerA) >> 8;
                    float fade = clampf((bodyT + 1.5f - py) / 3.0f, 0, 1);
                    if (ia) blend(dst, inner, (int)(ia * fade));
                }
                int s = cov(fabsf(d + sw * 0.5f) - sw * 0.5f);
                if (s) blend(dst, stroke, (s * strokeA) >> 8);
            }
        }
        // rotulo
        if (!b.nlab) return;
        Col ink = b.style == ACCENT ? CLOCK_INK : b.style == GRAY ? Col{205, 210, 226} : Col{112, 120, 142};
        for (int i = 0; i < b.nlab; i++) {
            const Txt& t = _txt[b.lab[i]];
            float w = textWidth(biruta::FONT_TEXT, t.s);
            float x = b.field ? b.l + 8 : cx - w * 0.5f;
            int base = b.nlab == 1 ? (int)lroundf(cy + 5.3f) : (int)lroundf(i == 0 ? cy - 2.6f : cy + 13.4f);
            p.text(biruta::FONT_TEXT, x, base, t.s, nullptr, ink, i == 0 ? 256 : 190);
        }
    }

    // Titulo da pagina: carinha de gato na cor e o nome.
    void drawTitle(cydcat::Painter& p) const {
        using namespace cydcat;
        if (p.y0 > 30) return;
        const Col a = _accent;
        p.circle(22, 14.5f, 6.0f, a);
        p.tri(16.2f, 12.6f, 16.6f, 6.2f, 21.0f, 9.4f, a);
        p.tri(27.8f, 12.6f, 27.4f, 6.2f, 23.0f, 9.4f, a);
        p.circle(19.9f, 14.6f, 1.0f, Col{20, 26, 44});
        p.circle(24.1f, 14.6f, 1.0f, Col{20, 26, 44});
        p.text(biruta::FONT_TEXT, 34, 20, _txt[_title].s, nullptr, CLOCK_INK);
    }

    static cydcat::Col ink(cydcat::Col c) {
        if (c.r == 255 && c.g == 255 && c.b == 255) return cydcat::CLOCK_INK;
        if (c.r == c.g && c.g == c.b) return c.r >= 160 ? cydcat::Col{178, 186, 208} : c.r >= 120 ? cydcat::Col{150, 160, 186} : cydcat::Col{100, 108, 130};
        return c;
    }

    void drawText(cydcat::Painter& p, const Txt& t) const {
        using namespace cydcat;
        if (t.mode == LABEL || t.mode == TITLE) return;
        float mid = SY(t.ly + 3.5f);
        if (mid + 30 < p.y0 || mid - 30 >= p.y1) return;
        Col c = ink(t.c);
        int base = (int)lroundf(mid + 5.3f);
        switch (t.mode) {
            case BIG: {
                float w = textWidth(biruta::FONT_BIG, t.s);
                int bb = (int)lroundf(mid + 12);
                p.text(biruta::FONT_BIG, 160 - w * 0.5f + 1, bb + 1, t.s, nullptr, Col{0, 0, 0}, 80);
                p.text(biruta::FONT_BIG, 160 - w * 0.5f, bb, t.s, nullptr, c);
                break;
            }
            case CENTER:
                p.text(biruta::FONT_TEXT, 160 - textWidth(biruta::FONT_TEXT, t.s) * 0.5f, base, t.s, nullptr, c);
                break;
            case TABLE: {  // cada palavra na sua coluna da grade 6x8 original
                const char* q = t.s;
                int col = 0;
                while (*q) {
                    if (*q == ' ') { q++; col++; continue; }
                    const char* w0 = q;
                    int n = 0;
                    while (*q && *q != ' ') { nextCp(q); n++; }
                    p.text(biruta::FONT_TEXT, SX(t.lx + col * 6), base, w0, q, c);
                    col += n;
                }
                break;
            }
            default:
                p.text(biruta::FONT_TEXT, SX(t.lx), base, t.s, nullptr, c);
                break;
        }
    }
};
