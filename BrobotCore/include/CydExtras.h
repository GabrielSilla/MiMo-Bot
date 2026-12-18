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
    // Menu de configuracao na tela. Abre com um toque no canto superior
    // direito (sx >= 260, sy <= 70, pixels da tela 320x240). Paginas:
    // principal -> Tema / Cor / Brilho / Filtro CRT / Jogos. Cada escolha usa a
    // mesma porta do comando equivalente do PC (THEME, CLASSICCOLOR, BRIGHTNESS,
    // SCANLINES, PONG/RPG START), entao o Core segue decidindo tudo. Escolher
    // fecha o menu; VOLTAR sobe uma pagina; 15 s sem toque fecha. Enquanto
    // aberto consome todo toque (o "Hihi!" nao dispara). `allowed` = PC
    // conectado e fora de minigame/STREAM. Retorna true se consumiu o toque.
    bool updateMenu(Personality& personality, DeviceSettings& settings, PongGame& pong, RpgBattle& rpg,
                    unsigned long now, bool allowed, bool touchedNow, int sx, int sy) {
        bool edge = touchedNow && !_menuWasTouched;
        _menuWasTouched = touchedNow;

        if (!allowed) { _menuOpen = false; return false; }

        if (!_menuOpen) {
            if (touchedNow && sx >= 260 && sy <= 70) {
                if (edge) { _menuOpen = true; _menuPage = PAGE_MAIN; _menuOpenedAt = now; _menuLastActivity = now; }
                return true;  // dedo no canto: nao conta como "Hihi!"
            }
            return false;
        }

        if (now - _menuLastActivity > MENU_IDLE_MS) { _menuOpen = false; return true; }
        if (edge && now - _menuOpenedAt > 400) {
            _menuLastActivity = now;
            if (_menuPage == PAGE_NET) { _menuPage = PAGE_MAIN; return true; }  // qualquer toque volta
            int ly = sy * 8 / 15;  // pixel da tela -> canvas logico 160x128
            int row = (ly - MENU_FIRST_ROW_Y) / MENU_ROW_H;
            int count = pageRows(_menuPage);
            if (ly >= MENU_FIRST_ROW_Y && row >= 0 && row < count) {
                bool isBack = (row == count - 1);
                if (isBack) {
                    if (_menuPage == PAGE_MAIN) _menuOpen = false; else _menuPage = PAGE_MAIN;
                } else {
                    switch (_menuPage) {
                        case PAGE_MAIN:
                            if (row == 3) {  // Filtro CRT: alterna direto
                                settings.onScanlinesCommand(settings.scanlinesEnabled() ? "OFF" : "ON");
                                CydStandalone::save("crt", settings.scanlinesEnabled() ? "ON" : "OFF");
                                _menuOpen = false;
                            } else {
                                _menuPage = (row == 0) ? PAGE_THEME : (row == 1) ? PAGE_COLOR : (row == 2) ? PAGE_BRIGHT : (row == 4) ? PAGE_GAMES : PAGE_NET;
                            }
                            break;
                        case PAGE_THEME: personality.onThemeCommand(MENU_THEMES[row], now); CydStandalone::save("theme", MENU_THEMES[row]); _menuOpen = false; break;
                        case PAGE_COLOR: personality.onClassicColorCommand(MENU_COLORS[row]); CydStandalone::save("color", MENU_COLORS[row]); _menuOpen = false; break;
                        case PAGE_BRIGHT: settings.onBrightnessCommand(MENU_BRIGHT[row]); CydStandalone::save("bright", MENU_BRIGHT[row]); _menuOpen = false; break;
                        case PAGE_GAMES:
                            _menuOpen = false;
                            if (row == 0) pong.onCommand("START", now); else rpg.onCommand("START", now);
                            break;
                    }
                }
            }
        }
        return true;
    }

    bool menuOpen() const { return _menuOpen; }

    void renderMenu(IDisplay& display, const DeviceSettings& settings, const CydNetInfo& net) const {
        if (_menuPage == PAGE_NET) { renderNetwork(display, net); return; }
        static const char* TITLES[] = {"CONFIGURAR", "TEMA", "COR (TEMA DEFAULT)", "BRILHO %", "JOGOS", "REDE"};
        display.drawText(TITLES[_menuPage], 6, 3, 255, 255, 255);
        int count = pageRows(_menuPage);
        for (int i = 0; i < count; i++) {
            int y = MENU_FIRST_ROW_Y + i * MENU_ROW_H;
            bool back = (i == count - 1);
            char label[24];
            rowLabel(_menuPage, i, settings, label, sizeof(label));
            display.drawRoundedRect(6, y, 148, MENU_ROW_H - 1, 2, back ? 120 : 0, back ? 120 : 200, back ? 120 : 255);
            display.drawText(label, 12, y + 2, back ? 160 : 255, back ? 160 : 255, back ? 160 : 255);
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
    static const int MENU_FIRST_ROW_Y = 14;
    static const int MENU_ROW_H = 12;  // 9 linhas cabem em 128 px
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

    // Numero de linhas da pagina, contando o VOLTAR no fim.
    static int pageRows(MenuPage p) {
        switch (p) {
            case PAGE_MAIN: return 7;    // Tema, Cor, Brilho, CRT, Jogos, Rede, Fechar
            case PAGE_THEME: return 9;   // 8 temas + Voltar
            case PAGE_COLOR: return 7;   // 6 cores + Voltar
            case PAGE_BRIGHT: return 6;  // 5 niveis + Voltar
            default: return 3;           // Pong, Batalha RPG, Voltar
        }
    }

    static void rowLabel(MenuPage p, int i, const DeviceSettings& settings, char* out, size_t n) {
        if (i == pageRows(p) - 1) { snprintf(out, n, p == PAGE_MAIN ? "FECHAR" : "VOLTAR"); return; }
        switch (p) {
            case PAGE_MAIN: {
                static const char* L[] = {"TEMA", "COR", "BRILHO", "", "JOGOS", "REDE"};
                if (i == 3) snprintf(out, n, "FILTRO CRT: %s", settings.scanlinesEnabled() ? "LIGADO" : "DESLIG.");
                else snprintf(out, n, "%s", L[i]);
                break;
            }
            case PAGE_THEME: snprintf(out, n, "%s", MENU_THEMES[i]); break;
            case PAGE_COLOR: snprintf(out, n, "%s", MENU_COLORS[i]); break;
            case PAGE_BRIGHT: snprintf(out, n, "%s%s", MENU_BRIGHT[i], settings.brightness() == atoi(MENU_BRIGHT[i]) ? "  <" : ""); break;
            default: snprintf(out, n, i == 0 ? "PONG" : "BATALHA RPG"); break;
        }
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
