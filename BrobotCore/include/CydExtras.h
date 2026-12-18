#pragma once

// Extras da ESP32 CYD que o hardware original (C3 + ST7735) não tem: LED RGB
// da placa e reação ao toque (o XPT2046 é lido por CydPanel.h, no SPI do
// display). Só compilado com BROBOT_CYD == 1.
//
// Segue a regra do projeto (Core decide, ver CLAUDE.md): o LED apenas espelha a
// expressão que a Personality já escolheu, e um toque entra pela mesma porta
// que um comando FACE/MSG vindo do PC (Personality::onFaceCommand), sem
// desenhar nada por conta própria.

#include <Arduino.h>
#include "Face.h"
#include "Personality.h"
#include "IDisplay.h"
#include "DeviceSettings.h"
#include "CydStandalone.h"
#include "PongGame.h"
#include "RpgBattle.h"

class CydExtras {
public:
    // Chamar uma vez no setup().
    void begin() {
        pinMode(LED_R, OUTPUT);
        pinMode(LED_G, OUTPUT);
        pinMode(LED_B, OUTPUT);
        setLed(false, false, false);
    }

    // Chamar todo loop(). `active` = há um PC conectado e nenhum minigame/STREAM
    // em andamento; fora disso o LED apaga e o toque é ignorado.
    // `touchedNow` = há um dedo na tela (só é lido quando `active`).
    void update(Personality& personality, unsigned long now, bool active, bool touchedNow) {
        if (!active) {
            setLed(false, false, false);
            _wasTouched = false;
            _tapAt = 0;
            return;
        }

        FaceState state = personality.currentState();
        updateLed(state);
        updateTouch(personality, state, now, touchedNow);
    }

private:
    // LED RGB da CYD (ativo em LOW).
    static constexpr uint8_t LED_R = 4, LED_G = 16, LED_B = 17;

    static constexpr unsigned long TAP_REACTION_MS = 3000;
    static constexpr unsigned long TAP_DEBOUNCE_MS = 400;
    static constexpr const char* TAP_MESSAGE = "Hihi!";

    bool _wasTouched = false;
    unsigned long _lastTapAt = 0;
    unsigned long _tapAt = 0;

    void setLed(bool r, bool g, bool b) {
        digitalWrite(LED_R, r ? LOW : HIGH);
        digitalWrite(LED_G, g ? LOW : HIGH);
        digitalWrite(LED_B, b ? LOW : HIGH);
    }

    void updateLed(const FaceState& state) {
        if (state.isNotification) {
            setLed(true, false, true);  // roxo: notificação em tela cheia
            return;
        }
        switch (state.expression) {
            case Expression::HAPPY: case Expression::FINISHED:
            case Expression::MUSIC: case Expression::ACHIEVEMENT:
                setLed(false, true, false); break;           // verde
            case Expression::SAD:
                setLed(false, false, true); break;           // azul
            case Expression::ANGRY: case Expression::FAILED: case Expression::SWEATING:
                setLed(true, false, false); break;           // vermelho
            case Expression::THINKING: case Expression::READING: case Expression::BUILDING:
                setLed(true, true, false); break;            // amarelo
            case Expression::WATCHING: case Expression::MEETING: case Expression::PLAYING:
                setLed(false, true, true); break;            // ciano
            default:
                setLed(false, false, false); break;          // dormindo/neutro: apagado
        }
    }

public:
    // Menu de configuracao na tela. Abre com um toque no icone no topo, ao
    // centro (renderMenuIcon). Paginas:
    // principal -> Tema / Cor / Brilho / Filtro CRT / Jogos. Cada escolha usa a
    // mesma porta do comando equivalente do PC (THEME, CLASSICCOLOR, BRIGHTNESS,
    // SCANLINES, PONG/RPG START), entao o Core segue decidindo tudo. Escolher
    // fecha o menu; os botoes formam uma grade; VOLTAR sobe uma pagina; 15 s sem toque fecha. Enquanto
    // aberto consome todo toque (o "Hihi!" nao dispara). `allowed` = PC
    // conectado e fora de minigame/STREAM. Retorna true se consumiu o toque.
    bool updateMenu(Personality& personality, DeviceSettings& settings, PongGame& pong, RpgBattle& rpg,
                    unsigned long now, bool allowed, bool touchedNow, int sx, int sy) {
        bool edge = touchedNow && !_menuWasTouched;
        _menuWasTouched = touchedNow;

        if (!allowed) { _menuOpen = false; return false; }

        if (!_menuOpen) {
            if (touchedNow && sx >= 115 && sx <= 205 && sy <= 48) {  // area do icone, com folga
                if (edge) { _menuOpen = true; _menuPage = PAGE_MAIN; _menuOpenedAt = now; _menuLastActivity = now; }
                return true;  // dedo no icone: nao conta como "Hihi!"
            }
            return false;
        }

        if (now - _menuLastActivity > MENU_IDLE_MS) { _menuOpen = false; return true; }
        if (edge && now - _menuOpenedAt > 400) {
            _menuLastActivity = now;
            if (_menuPage == PAGE_NET) { _menuPage = PAGE_MAIN; return true; }  // qualquer toque volta
            // pixel da tela -> canvas logico 160x128 (inverso do present())
            int lx = (sx - 10) * 8 / 15, ly = sy * 8 / 15;
            int count = pageCount(_menuPage);
            for (int i = 0; i < count; i++) {
                int x, y, w, h;
                tileRect(count, i, x, y, w, h);
                if (lx < x || lx >= x + w || ly < y || ly >= y + h) continue;
                if (i == count - 1) {
                    if (_menuPage == PAGE_MAIN) _menuOpen = false; else _menuPage = PAGE_MAIN;
                } else {
                    select(i, personality, settings, pong, rpg, now);
                }
                break;
            }
        }
        return true;
    }

    bool menuOpen() const { return _menuOpen; }

    // Botao de menu (tres riscos) no topo, entre o clima e o relogio. Fundo
    // proprio para aparecer em qualquer tema.
    void renderMenuIcon(IDisplay& display) const {
        display.fillRect(70, 0, 20, 13, 0, 0, 0);
        display.drawRoundedRect(70, 0, 20, 13, 3, 0, 200, 255);
        for (int i = 0; i < 3; i++) display.fillRect(74, 3 + i * 3, 12, 1, 255, 255, 255);
    }

    void renderMenu(IDisplay& display, const DeviceSettings& settings, const CydNetInfo& net) const {
        if (_menuPage == PAGE_NET) { renderNetwork(display, net); return; }
        static const char* TITLES[] = {"CONFIGURAR", "TEMA", "COR (TEMA DEFAULT)", "BRILHO %", "JOGOS", "REDE"};
        display.drawText(TITLES[_menuPage], 6, 3, 255, 255, 255);
        int count = pageCount(_menuPage);
        for (int i = 0; i < count; i++) {
            int x, y, w, h;
            tileRect(count, i, x, y, w, h);
            bool back = (i == count - 1);
            uint8_t r = back ? 120 : 0, g = back ? 120 : 200, b = back ? 120 : 255;
            if (_menuPage == PAGE_COLOR && !back) tileColor(i, r, g, b);  // botao na propria cor
            display.drawRoundedRect(x, y, w, h, 4, r, g, b);
            display.drawRoundedRect(x + 1, y + 1, w - 2, h - 2, 3, r, g, b);
            // Rotulo em 1 ou 2 linhas ('\n'), centrado no botao.
            char label[24];
            tileLabel(_menuPage, i, settings, label, sizeof(label));
            char* second = strchr(label, '\n');
            if (second) *second++ = '\0';
            int ty = y + h / 2 - (second ? 8 : 3);
            uint8_t ink = back ? 170 : 255;
            display.drawText(label, x + (w - (int)strlen(label) * 6 + 1) / 2, ty, ink, ink, ink);
            if (second) display.drawText(second, x + (w - (int)strlen(second) * 6 + 1) / 2, ty + 10, ink, ink, ink);
        }
    }

    // Toque como controle dos minigames: entra pelas mesmas portas que o PC
    // (PongGame/RpgBattle::onCommand), então o Core continua decidindo tudo.
    //  - Pong: dedo na metade esquerda/direita segura a seta correspondente.
    //  - RPG: toque (borda de subida) no terço esquerdo = LEFT, direito = RIGHT,
    //    centro = CONFIRM.
    // `x` é a posição horizontal em pixels (0..319), válida só com touchedNow.
    void updateGames(PongGame& pong, RpgBattle& rpg, unsigned long now, bool touchedNow, int x) {
        int dir = 0;
        if (pong.isActive() && touchedNow) dir = (x < 160) ? -1 : 1;
        if (dir != _pongDir) {
            if (_pongDir < 0) pong.onCommand("KEY LEFT UP", now);
            if (_pongDir > 0) pong.onCommand("KEY RIGHT UP", now);
            if (dir < 0) pong.onCommand("KEY LEFT DOWN", now);
            if (dir > 0) pong.onCommand("KEY RIGHT DOWN", now);
            _pongDir = dir;
        }

        if (rpg.isActive() && touchedNow && !_gameWasTouched && now - _rpgTapAt > RPG_TAP_DEBOUNCE_MS) {
            _rpgTapAt = now;
            if (x < 107) rpg.onCommand("LEFT", now);
            else if (x > 213) rpg.onCommand("RIGHT", now);
            else rpg.onCommand("CONFIRM", now);
        }
        _gameWasTouched = touchedNow;
    }

private:
    enum MenuPage { PAGE_MAIN = 0, PAGE_THEME, PAGE_COLOR, PAGE_BRIGHT, PAGE_GAMES, PAGE_NET };
    static const unsigned long MENU_IDLE_MS = 15000;
    static constexpr const char* MENU_THEMES[8] = {"DEFAULT", "GATINHO", "MATRIX", "P2M2", "PEEMO84", "GAMEBOY", "TAMAGOTCHI", "XP"};
    static constexpr const char* MENU_COLORS[6] = {"BLUE", "GREEN", "AMBER", "RED", "PINK", "WHITE"};
    static constexpr const char* MENU_BRIGHT[5] = {"100", "75", "50", "25", "10"};
    bool _menuOpen = false;
    bool _menuWasTouched = false;
    MenuPage _menuPage = PAGE_MAIN;
    unsigned long _menuOpenedAt = 0;
    unsigned long _menuLastActivity = 0;

    static void renderNetwork(IDisplay& d, const CydNetInfo& net) {
        char line[27];
        int y = 4;
        auto put = [&]() { d.drawText(line, 4, y, 255, 255, 255); y += 14; };
        snprintf(line, sizeof(line), "Rede: %s", WiFi.SSID().c_str()); put();
        int rssi = WiFi.RSSI();
        snprintf(line, sizeof(line), "Sinal: %d dBm %s", rssi, rssi > -60 ? "(bom)" : rssi > -75 ? "(medio)" : "(fraco)"); put();
        snprintf(line, sizeof(line), "IP: %s", WiFi.localIP().toString().c_str()); put();
        if (net.internetMs >= 0) snprintf(line, sizeof(line), "Internet: ok, %d ms", (int)net.internetMs);
        else snprintf(line, sizeof(line), "Internet: %s", net.internetMs == -1 ? "sem conexao" : "testando...");
        put();
        if (net.devices >= 0) snprintf(line, sizeof(line), "Aparelhos na rede: %d", (int)net.devices);
        else snprintf(line, sizeof(line), "Aparelhos: procurando...");
        put();
        snprintf(line, sizeof(line), "Cidade: %s", net.located ? net.city : "..."); put();
        d.drawText("Toque para voltar", 4, 112, 160, 160, 160);
    }

    // Botoes da pagina, contando o VOLTAR/FECHAR no fim.
    static int pageCount(MenuPage p) {
        switch (p) {
            case PAGE_MAIN: return 7;    // Tema, Cor, Brilho, CRT, Jogos, Rede, Fechar
            case PAGE_THEME: return 9;   // 8 temas + Voltar
            case PAGE_COLOR: return 7;   // 6 cores + Voltar
            case PAGE_BRIGHT: return 6;  // 5 niveis + Voltar
            default: return 3;           // Pong, Batalha RPG, Voltar
        }
    }

    // Grade centrada abaixo do titulo, a mais quadrada possivel no canvas 160x128.
    static void tileRect(int count, int i, int& x, int& y, int& w, int& h) {
        const int GAP = 3, TOP = 14, AREA_H = 112;
        int cols = count <= 3 ? count : (count <= 6 || count == 9) ? 3 : 4;
        int rows = (count + cols - 1) / cols;
        w = (160 - GAP * (cols + 1)) / cols;
        h = (AREA_H - GAP * (rows - 1)) / rows;
        if (h > w) h = w;  // nunca mais alto que largo
        x = (160 - (cols * w + (cols - 1) * GAP)) / 2 + (i % cols) * (w + GAP);
        y = TOP + (AREA_H - (rows * h + (rows - 1) * GAP)) / 2 + (i / cols) * (h + GAP);
    }

    static void tileLabel(MenuPage p, int i, const DeviceSettings& settings, char* out, size_t n) {
        if (i == pageCount(p) - 1) { snprintf(out, n, p == PAGE_MAIN ? "FECHAR" : "VOLTAR"); return; }
        switch (p) {
            case PAGE_MAIN: {
                static const char* L[] = {"TEMA", "COR", "BRILHO", "", "JOGOS", "REDE"};
                if (i == 3) snprintf(out, n, "CRT\n%s", settings.scanlinesEnabled() ? "SIM" : "NAO");
                else snprintf(out, n, "%s", L[i]);
                break;
            }
            // "TAMAGOTCHI" nao cabe num botao: rotulo curto.
            case PAGE_THEME: snprintf(out, n, "%s", i == 6 ? "TAMA" : MENU_THEMES[i]); break;
            case PAGE_COLOR: snprintf(out, n, "%s", MENU_COLORS[i]); break;
            case PAGE_BRIGHT: snprintf(out, n, settings.brightness() == atoi(MENU_BRIGHT[i]) ? "%s%%\nATUAL" : "%s%%", MENU_BRIGHT[i]); break;
            default: snprintf(out, n, i == 0 ? "PONG" : "RPG"); break;
        }
    }

    static void tileColor(int i, uint8_t& r, uint8_t& g, uint8_t& b) {
        static const uint8_t C[6][3] = {{0, 200, 255}, {60, 230, 90}, {255, 176, 0}, {255, 60, 60}, {255, 110, 180}, {255, 255, 255}};
        r = C[i][0]; g = C[i][1]; b = C[i][2];
    }

    void select(int i, Personality& personality, DeviceSettings& settings, PongGame& pong, RpgBattle& rpg, unsigned long now) {
        switch (_menuPage) {
            case PAGE_MAIN:
                if (i == 3) {  // Filtro CRT: alterna direto
                    settings.onScanlinesCommand(settings.scanlinesEnabled() ? "OFF" : "ON");
                    CydStandalone::save("crt", settings.scanlinesEnabled() ? "ON" : "OFF");
                    _menuOpen = false;
                } else {
                    _menuPage = (i == 0) ? PAGE_THEME : (i == 1) ? PAGE_COLOR : (i == 2) ? PAGE_BRIGHT : (i == 4) ? PAGE_GAMES : PAGE_NET;
                }
                return;
            case PAGE_THEME: personality.onThemeCommand(MENU_THEMES[i], now); CydStandalone::save("theme", MENU_THEMES[i]); break;
            case PAGE_COLOR: personality.onClassicColorCommand(MENU_COLORS[i]); CydStandalone::save("color", MENU_COLORS[i]); break;
            case PAGE_BRIGHT: settings.onBrightnessCommand(MENU_BRIGHT[i]); CydStandalone::save("bright", MENU_BRIGHT[i]); break;
            case PAGE_GAMES:
                if (i == 0) pong.onCommand("START", now); else rpg.onCommand("START", now);
                break;
            default: break;
        }
        _menuOpen = false;
    }

    static const unsigned long RPG_TAP_DEBOUNCE_MS = 250;
    int _pongDir = 0;
    bool _gameWasTouched = false;
    unsigned long _rpgTapAt = 0;

    void updateTouch(Personality& personality, const FaceState& state, unsigned long now, bool touchedNow) {
        if (touchedNow && !_wasTouched && now - _lastTapAt > TAP_DEBOUNCE_MS) {
            _lastTapAt = now;
            _tapAt = now;
            personality.onFaceCommand("HAPPY", now);
            personality.onMessageCommand(TAP_MESSAGE, now);
        }
        _wasTouched = touchedNow;

        // Desfaz a reação só se ainda for a nossa (um FACE do PC nesse meio
        // tempo troca a expressão e deixa de ser HAPPY).
        if (_tapAt != 0 && now - _tapAt > TAP_REACTION_MS) {
            _tapAt = 0;
            if (state.expression == Expression::HAPPY) {
                personality.onFaceCommand("NEUTRAL", now);
                personality.onMessageCommand("", now);
            }
        }
    }
};
