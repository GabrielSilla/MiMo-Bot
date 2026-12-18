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
#include "CydSpotify.h"
#include "CydDev.h"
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
        if (dev && dev->showing()) setLed(false, false, false);  // IA trabalhando: LED apagado
        else updateLed(state);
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
    // Menu de configuracao na tela. Abre com um toque no icone na base, ao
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
            if (touchedNow && sx >= 100 && sx <= 220 && sy >= 196) {  // area do icone, com folga
                if (edge) { _menuOpen = true; _menuPage = PAGE_MAIN; _menuOpenedAt = now; _menuLastActivity = now; }
                return true;  // dedo no icone: nao conta como "Hihi!"
            }
            return false;
        }

        if (now - _menuLastActivity > (_menuPage == PAGE_MUSIC ? 300000UL : _menuPage == PAGE_NET ? 60000UL : MENU_IDLE_MS)) { _menuOpen = false; return true; }
        if (edge && now - _menuOpenedAt > 400) {
            _menuLastActivity = now;
            // pixel da tela -> canvas logico 160x128 (inverso do present())
            int lx = (sx - 10) * 8 / 15, ly = sy * 8 / 15;
            if (_menuPage == PAGE_NET) {
                if (ly < NET_BTN_Y - 4) return true;
                for (int i = 0; i < 4; i++) {
                    if (lx < netButtonX(i) || lx >= netButtonX(i) + NET_BTN_W) continue;
                    if (i == 0) _netAction = NET_TEST;
                    else if (i == 1) _netAction = NET_PORTAL;
                    else if (i == 2) _netAction = NET_TOGGLE;
                    else _menuPage = PAGE_MAIN;
                }
                return true;
            }
            if (_menuPage == PAGE_MUSIC) {
                for (int i = 0; i < 6; i++) {
                    int x, y;
                    musicRect(i, x, y);
                    if (lx < x || lx >= x + MUSIC_W || ly < y || ly >= y + MUSIC_H) continue;
                    if (i == 5) _menuPage = PAGE_MAIN;
                    else _musicAction = static_cast<CydSpotify::Command>(CydSpotify::PREVIOUS + i);
                }
                return true;
            }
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

    CydDev* dev = nullptr;  // botao IA do menu

    bool menuOpen() const { return _menuOpen; }
    bool musicOpen() const { return _menuOpen && _menuPage == PAGE_MUSIC; }
    CydSpotify::Command takeMusicAction() {
        CydSpotify::Command c = _musicAction;
        _musicAction = CydSpotify::NONE;
        return c;
    }

    // Pedido feito na pagina REDE, para o main.cpp executar (uma vez).
    enum NetAction { NET_NONE, NET_TEST, NET_PORTAL, NET_TOGGLE };
    NetAction takeNetAction() { NetAction a = _netAction; _netAction = NET_NONE; return a; }

    // Botao de menu (tres riscos) na base, ao centro. A caixa de mensagem sobe na
    // CYD (ver Face.cpp) para ele nao tapar o texto. Segue a cor do menu COR.
    void renderMenuIcon(IDisplay& display, ClassicColor color) const {
        uint8_t r, g, b;
        cydThemeColor(color, r, g, b);
        display.fillRect(63, 115, 34, 13, 0, 0, 0);
        display.drawRoundedRect(63, 115, 34, 13, 3, r, g, b);
        for (int i = 0; i < 3; i++) display.fillRect(70, 117 + i * 3, 20, 2, r, g, b);
    }

    void renderMenu(IDisplay& display, const DeviceSettings& settings, const CydNetInfo& net, const CydSpotifyInfo& music,
                    ClassicColor color) const {
        uint8_t ar, ag, ab;  // cor de destaque escolhida
        cydThemeColor(color, ar, ag, ab);
        if (_menuPage == PAGE_NET) { renderNetwork(display, net, ar, ag, ab); return; }
        if (_menuPage == PAGE_MUSIC) { renderMusic(display, music, ar, ag, ab); return; }
        static const char* TITLES[] = {"MENU", "TEMA", "COR (TEMA DEFAULT)", "BRILHO %", "JOGOS", "REDE"};
        display.drawText(TITLES[_menuPage], 6, 3, ar, ag, ab);
        int count = pageCount(_menuPage);
        for (int i = 0; i < count; i++) {
            int x, y, w, h;
            tileRect(count, i, x, y, w, h);
            bool back = (i == count - 1);
            uint8_t r = back ? 120 : ar, g = back ? 120 : ag, b = back ? 120 : ab;
            if (_menuPage == PAGE_COLOR && !back) cydThemeColor(static_cast<ClassicColor>(i), r, g, b);  // botao na propria cor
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
    enum MenuPage { PAGE_MAIN = 0, PAGE_THEME, PAGE_COLOR, PAGE_BRIGHT, PAGE_GAMES, PAGE_NET, PAGE_MUSIC };
    static const unsigned long MENU_IDLE_MS = 15000;
    static constexpr const char* MENU_THEMES[8] = {"DEFAULT", "GATINHO", "MATRIX", "P2M2", "PEEMO84", "GAMEBOY", "TAMAGOTCHI", "XP"};
    static constexpr const char* MENU_COLORS[6] = {"BLUE", "GREEN", "AMBER", "RED", "PINK", "WHITE"};
    static constexpr const char* MENU_BRIGHT[5] = {"100", "75", "50", "25", "10"};
    bool _menuOpen = false;
    bool _menuWasTouched = false;
    MenuPage _menuPage = PAGE_MAIN;
    unsigned long _menuOpenedAt = 0;
    unsigned long _menuLastActivity = 0;

    static const int MUSIC_W = 50, MUSIC_H = 27;
    CydSpotify::Command _musicAction = CydSpotify::NONE;
    // Botoes: |<<  TOCAR  >>|  /  VOL-  VOL+  VOLTAR
    static void musicRect(int i, int& x, int& y) {
        x = 2 + (i % 3) * 53;
        y = i < 3 ? 63 : 94;
    }

    static void renderMusic(IDisplay& d, const CydSpotifyInfo& m, uint8_t r, uint8_t g, uint8_t b) {
        char line[27];
        auto put = [&](const char* s, int y, uint8_t cr, uint8_t cg, uint8_t cb) {
            char cut[27];
            strlcpy(cut, s, sizeof(cut));
            d.drawText(cut, 3, y, cr, cg, cb);
        };
        put("MUSICA", 3, r, g, b);
        if (!m.linked) {
            put("Spotify nao conectado.", 16, 255, 255, 255);
            put("Abra no navegador:", 28, 255, 255, 255);
            if (m.ip[0]) snprintf(line, sizeof(line), "http://%s", m.ip);
            else snprintf(line, sizeof(line), "(sem Wi-Fi)");
            put(line, 40, r, g, b);
        } else if (!m.loaded) {
            put("Carregando...", 16, 255, 255, 255);
        } else if (!m.active) {
            put("Nada tocando.", 16, 255, 255, 255);
            put("De o play no Spotify.", 28, 255, 255, 255);
        } else {
            // nome da musica em ate duas linhas
            put(m.track, 15, 255, 255, 255);
            if (strlen(m.track) > 26) put(m.track + 26, 24, 255, 255, 255);
            put(m.artist, 34, r, g, b);
            if (m.volume >= 0) snprintf(line, sizeof(line), "%.17s  %d%%", m.device, m.volume);
            else snprintf(line, sizeof(line), "%.26s", m.device);
            put(line, 44, 150, 150, 150);
        }
        if (m.error[0]) put(m.error, 54, 255, 90, 90);
        const char* labels[6] = {"|<<", m.playing ? "PAUSA" : "TOCAR", ">>|", "VOL -", "VOL +", "VOLTAR"};
        for (int i = m.linked ? 0 : 5; i < 6; i++) {
            int x, y;
            musicRect(i, x, y);
            bool back = (i == 5);
            d.drawRoundedRect(x, y, MUSIC_W, MUSIC_H, 4, back ? 120 : r, back ? 120 : g, back ? 120 : b);
            d.drawText(labels[i], x + (MUSIC_W - (int)strlen(labels[i]) * 6 + 1) / 2, y + 10, 255, 255, 255);
        }
    }

    static const int NET_BTN_W = 37;
    static const int NET_BTN_Y = 90;
    static int netButtonX(int i) { return 3 + i * 39; }
    NetAction _netAction = NET_NONE;

    static void renderNetwork(IDisplay& d, const CydNetInfo& net, uint8_t r, uint8_t g, uint8_t b) {
        char line[27];
        int y = 3;
        auto put = [&]() { d.drawText(line, 3, y, 255, 255, 255); y += 11; };
        bool on = CydStandalone::wifiOn();
        bool connected = on && WiFi.status() == WL_CONNECTED;
        if (connected) {
            snprintf(line, sizeof(line), "Rede: %s", WiFi.SSID().c_str()); put();
            int rssi = WiFi.RSSI();
            snprintf(line, sizeof(line), "Sinal: %d dBm %s", rssi, rssi > -60 ? "(bom)" : rssi > -75 ? "(medio)" : "(fraco)"); put();
            snprintf(line, sizeof(line), "IP: %s", WiFi.localIP().toString().c_str()); put();
            snprintf(line, sizeof(line), "Roteador: %s", WiFi.gatewayIP().toString().c_str()); put();
            if (net.internetMs >= 0) snprintf(line, sizeof(line), "Internet: ok, %d ms", (int)net.internetMs);
            else snprintf(line, sizeof(line), "Internet: %s", net.internetMs == -1 ? "sem conexao" : "testando...");
            put();
            if (net.devices >= 0) snprintf(line, sizeof(line), "Aparelhos na rede: %d", (int)net.devices);
            else snprintf(line, sizeof(line), "Aparelhos: procurando...");
            put();
            int k = net.speedKbps;
            if (k >= 0) snprintf(line, sizeof(line), "Download: %d.%d Mbps", k / 1000, (k % 1000) / 100);
            else snprintf(line, sizeof(line), "Download: %s", k == -3 ? "medindo..." : k == -1 ? "falhou" : "--");
            put();
        } else {
            snprintf(line, sizeof(line), on ? "Conectando..." : "Wi-Fi desligado"); put();
        }
        const char* labels[4] = {"TESTAR", "TROCAR", on ? "DESLIG" : "LIGAR", "VOLTAR"};
        for (int i = 0; i < 4; i++) {
            bool back = (i == 3);
            uint8_t cr = back ? 120 : r, cg = back ? 120 : g, cb = back ? 120 : b;
            d.drawRoundedRect(netButtonX(i), NET_BTN_Y, NET_BTN_W, 34, 4, cr, cg, cb);
            d.drawText(labels[i], netButtonX(i) + (NET_BTN_W - (int)strlen(labels[i]) * 6 + 1) / 2, NET_BTN_Y + 14, 255, 255, 255);
        }
    }

    // Botoes da pagina, contando o VOLTAR/FECHAR no fim.
    static int pageCount(MenuPage p) {
        switch (p) {
            case PAGE_MAIN: return 9;    // Tema, Cor, Brilho, CRT, Jogos, Rede, Musica, IA, Fechar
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

    void tileLabel(MenuPage p, int i, const DeviceSettings& settings, char* out, size_t n) const {
        if (i == pageCount(p) - 1) { snprintf(out, n, p == PAGE_MAIN ? "FECHAR" : "VOLTAR"); return; }
        switch (p) {
            case PAGE_MAIN: {
                static const char* L[] = {"TEMA", "COR", "BRILHO", "", "JOGOS", "REDE", "MUSICA", ""};
                if (i == 3) snprintf(out, n, "CRT\n%s", settings.scanlinesEnabled() ? "SIM" : "NAO");
                else if (i == 7) snprintf(out, n, "IA\n%s", dev && dev->enabled() ? "SIM" : "NAO");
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

    void select(int i, Personality& personality, DeviceSettings& settings, PongGame& pong, RpgBattle& rpg, unsigned long now) {
        switch (_menuPage) {
            case PAGE_MAIN:
                if (i == 3) {  // Filtro CRT: alterna direto
                    settings.onScanlinesCommand(settings.scanlinesEnabled() ? "OFF" : "ON");
                    CydStandalone::save("crt", settings.scanlinesEnabled() ? "ON" : "OFF");
                    _menuOpen = false;
                } else {
                    if (i == 6) { _menuPage = PAGE_MUSIC; return; }
                    if (i == 7) { if (dev) dev->toggle(); _menuOpen = false; return; }
                    _menuPage = (i == 0) ? PAGE_THEME : (i == 1) ? PAGE_COLOR : (i == 2) ? PAGE_BRIGHT : (i == 4) ? PAGE_GAMES : PAGE_NET;
                    if (_menuPage == PAGE_NET) _netAction = NET_TEST;  // mede ao abrir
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
