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
#include "CydFocus.h"
#include "CydGallery.h"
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
    // em andamento; fora disso o LED apaga e o toque é ignorado. A IA parada esperando
    // você (dev->alerting()) deixa o LED vermelho até com menu ou jogo aberto.
    // `touchedNow` = há um dedo na tela (só é lido quando `active`).
    void update(Personality& personality, unsigned long now, bool active, bool touchedNow) {
        bool alert = dev && dev->alerting();
        if (!active) {
            setLed(alert, false, false);
            _wasTouched = false;
            _tapAt = 0;
            return;
        }

        FaceState state = personality.currentState();
        if (alert) setLed(true, false, false);
        else if (dev && dev->showing()) setLed(false, false, false);  // IA trabalhando: LED apagado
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

        if (!allowed) { _menuOpen = false; _menuShownLast = false; return false; }

        // O toque que fechou o menu (FECHAR, um tema, CRT...) fica com o menu ate o
        // dedo sair: senao a tela inicial o pega como "Hihi!" ou reabre o menu.
        if (_menuShownLast && !_menuOpen && touchedNow) _swallowTouch = true;
        _menuShownLast = _menuOpen;
        if (_swallowTouch) {
            if (touchedNow) return true;
            _swallowTouch = false;
        }

        if (!_menuOpen) {
            if (touchedNow && sx >= 100 && sx <= 220 && sy >= 196) {  // area do icone, com folga
                if (edge) { _menuOpen = true; _menuPage = PAGE_MAIN; _menuOpenedAt = now; _menuLastActivity = now; }
                return true;  // dedo no icone: nao conta como "Hihi!"
            }
            return false;
        }

        if (now - _menuLastActivity > (_menuPage == PAGE_MUSIC || _menuPage == PAGE_CHAT ? 300000UL : _menuPage == PAGE_AI ? 120000UL : _menuPage == PAGE_NET || _menuPage == PAGE_FOCUS ? 60000UL : _menuPage >= PAGE_WEATHER ? 30000UL : MENU_IDLE_MS)) { _menuOpen = false; return true; }
        if (edge && now - _menuOpenedAt > 400) {
            _menuLastActivity = now;
            // pixel da tela -> canvas logico 160x128 (inverso do present())
            int lx = (sx - 10) * 8 / 15, ly = sy * 8 / 15;
            if (_menuPage == PAGE_CHAT) {
                if (!chat || chat->touch(lx, ly)) _menuPage = PAGE_MAIN;
                return true;
            }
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
            if (_menuPage == PAGE_AI) { touchAi(lx, ly); return true; }
            if (_menuPage == PAGE_FOCUS || _menuPage == PAGE_WEATHER || _menuPage == PAGE_REMIND || _menuPage == PAGE_FOCUSCFG || _menuPage == PAGE_PHOTOS) {
                if (ly < 18 && lx >= TOP_BTN_X - 6) {  // botao do canto superior
                    if (_menuPage == PAGE_FOCUS) _menuPage = PAGE_FOCUSCFG;
                    else if (_menuPage == PAGE_FOCUSCFG && focus) focus->toggleAuto();
                    else if (_menuPage == PAGE_WEATHER && standalone) standalone->toggleShowWeather();
                    else if (_menuPage == PAGE_REMIND && standalone) standalone->toggleNightQuiet();
                    else if (_menuPage == PAGE_PHOTOS && gallery) gallery->toggleGalleryFrame();
                    return true;
                }
                if (ly < NET_BTN_Y - 4) return true;
                for (int i = 0; i < 4; i++) {
                    if (lx < netButtonX(i) || lx >= netButtonX(i) + NET_BTN_W) continue;
                    if (i == 3) _menuPage = _menuPage == PAGE_FOCUSCFG ? PAGE_FOCUS : PAGE_MAIN;
                    else if (_menuPage == PAGE_PHOTOS && gallery) {
                        if (i == 0) { gallery->open(); if (gallery->viewing()) _menuOpen = false; }
                        else if (i == 1) gallery->cycleAuto();
                        else gallery->cycleFrame();
                    } else if (_menuPage == PAGE_FOCUSCFG && focus) {
                        if (i == 0) focus->cycleFocus();
                        else if (i == 1) focus->cycleShort();
                        else focus->cycleLong();
                    } else if (_menuPage == PAGE_FOCUS && focus) {
                        if (i == 0) focus->startPause(now);
                        else if (i == 1) focus->skip();
                        else focus->reset();
                    } else if (_menuPage == PAGE_REMIND && standalone) {
                        if (i == 0) standalone->cycleWater(now);
                        else if (i == 1) standalone->cyclePause(now);
                        else standalone->toggleThoughts(now);
                    }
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
    int aiCols = 26;        // letras por linha na pagina IA (o main pede 32 para o menu da Gatinho)
    CydFocus* focus = nullptr;
    CydGallery* gallery = nullptr;
    CydChat* chat = nullptr;  // pagina CHAT
    CydStandalone* standalone = nullptr;  // lembretes

    void closeMenu() { _menuOpen = false; }
    // A captura (@SHOT) prende o loop por ~14 s: nao deixa o menu fechar por inatividade.
    void menuKeepAlive(unsigned long now) { _menuLastActivity = now; }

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
    // Com o Pomodoro em andamento, o tempo restante fica ao lado do icone.
    void renderMenuIcon(IDisplay& display, ClassicColor color) const {
        uint8_t r, g, b;
        cydThemeColor(color, r, g, b);
        display.fillRect(63, 115, 34, 13, 0, 0, 0);
        display.drawRoundedRect(63, 115, 34, 13, 3, r, g, b);
        for (int i = 0; i < 3; i++) display.fillRect(70, 117 + i * 3, 20, 2, r, g, b);
        if (focus && focus->started()) {
            char left[8];
            focus->clock(millis(), left, sizeof(left));
            display.fillRect(100, 117, 33, 10, 0, 0, 0);
            display.drawText(left, 102, 118, r, g, b);
        }
    }

    void renderMenu(IDisplay& display, const DeviceSettings& settings, const CydNetInfo& net, const CydSpotifyInfo& music,
                    ClassicColor color) const {
        uint8_t ar, ag, ab;  // cor de destaque escolhida
        cydThemeColor(color, ar, ag, ab);
        if (_menuPage == PAGE_NET) { renderNetwork(display, net, ar, ag, ab); return; }
        if (_menuPage == PAGE_MUSIC) { renderMusic(display, music, ar, ag, ab); return; }
        if (_menuPage == PAGE_FOCUS) { renderFocus(display, ar, ag, ab); return; }
        if (_menuPage == PAGE_WEATHER) { renderWeather(display, net, ar, ag, ab); return; }
        if (_menuPage == PAGE_REMIND) { renderReminders(display, ar, ag, ab); return; }
        if (_menuPage == PAGE_FOCUSCFG) { renderFocusConfig(display, ar, ag, ab); return; }
        if (_menuPage == PAGE_PHOTOS) { renderPhotos(display, ar, ag, ab); return; }
        if (_menuPage == PAGE_CHAT) { if (chat) chat->render(display, ar, ag, ab); return; }
        if (_menuPage == PAGE_AI) { renderAi(display, ar, ag, ab); return; }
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
    enum MenuPage { PAGE_MAIN = 0, PAGE_THEME, PAGE_COLOR, PAGE_BRIGHT, PAGE_GAMES, PAGE_NET, PAGE_MUSIC, PAGE_FOCUS, PAGE_WEATHER, PAGE_REMIND, PAGE_FOCUSCFG, PAGE_PHOTOS, PAGE_CHAT, PAGE_AI };
    static const unsigned long MENU_IDLE_MS = 15000;
    static constexpr const char* MENU_THEMES[8] = {"DEFAULT", "GATINHO", "MATRIX", "P2M2", "PEEMO84", "GAMEBOY", "TAMAGOTCHI", "XP"};
    static constexpr const char* MENU_COLORS[6] = {"BLUE", "GREEN", "AMBER", "RED", "PINK", "WHITE"};
    static constexpr const char* MENU_BRIGHT[5] = {"100", "75", "50", "25", "10"};
    bool _menuOpen = false;
    bool _menuShownLast = false;  // menu aberto na chamada anterior de updateMenu
    bool _swallowTouch = false;   // ignorando o resto do toque que fechou o menu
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

    // Fileira de ate 4 botoes na base (o ultimo e VOLTAR); rotulo vazio = sem botao.
    static void renderRow(IDisplay& d, const char* const labels[4], uint8_t r, uint8_t g, uint8_t b) {
        for (int i = 0; i < 4; i++) {
            if (!labels[i][0]) continue;
            bool back = (i == 3);
            d.drawRoundedRect(netButtonX(i), NET_BTN_Y, NET_BTN_W, 34, 4, back ? 120 : r, back ? 120 : g, back ? 120 : b);
            d.drawText(labels[i], netButtonX(i) + (NET_BTN_W - (int)strlen(labels[i]) * 6 + 1) / 2, NET_BTN_Y + 14, 255, 255, 255);
        }
    }

    static void centered(IDisplay& d, const char* s, int y, uint8_t r, uint8_t g, uint8_t b) {
        d.drawText(s, (160 - (int)strlen(s) * 6 + 1) / 2, y, r, g, b);
    }

    static const int TOP_BTN_X = 106;
    static void topButton(IDisplay& d, const char* label, uint8_t r, uint8_t g, uint8_t b) {
        d.drawRoundedRect(TOP_BTN_X, 1, 52, 13, 3, r, g, b);
        d.drawText(label, TOP_BTN_X + (52 - (int)strlen(label) * 6 + 1) / 2, 4, 255, 255, 255);
    }

    void renderFocusConfig(IDisplay& d, uint8_t r, uint8_t g, uint8_t b) const {
        if (!focus) return;
        char line[27];
        d.drawText("AJUSTES", 6, 3, r, g, b);
        topButton(d, focus->autoStart() ? "AUTO SIM" : "AUTO NAO", r, g, b);
        snprintf(line, sizeof(line), "Foco: %d min", focus->focusMin()); d.drawText(line, 3, 22, 255, 255, 255);
        snprintf(line, sizeof(line), "Pausa: %d min", focus->shortMin()); d.drawText(line, 3, 34, 255, 255, 255);
        snprintf(line, sizeof(line), "Pausa longa: %d min", focus->longMin()); d.drawText(line, 3, 46, 255, 255, 255);
        d.drawText("AUTO: segue sozinho.", 3, 64, 150, 150, 150);
        d.drawText("Toque para mudar.", 3, 76, 150, 150, 150);
        const char* labels[4] = {"FOCO", "PAUSA", "LONGA", "VOLTAR"};
        renderRow(d, labels, r, g, b);
    }

    void renderPhotos(IDisplay& d, uint8_t r, uint8_t g, uint8_t b) const {
        if (!gallery) return;
        char line[27];
        d.drawText("FOTOS", 6, 3, r, g, b);
        topButton(d, gallery->galleryFrame() ? "MOLD SIM" : "MOLD NAO", r, g, b);
        if (gallery->count() < 0) d.drawText("Memoria indisponivel.", 3, 17, 255, 90, 90);
        else {
            if (gallery->cardFound()) snprintf(line, sizeof(line), "Placa %d  Cartao %d", gallery->boardCount(), gallery->cardCount());
            else snprintf(line, sizeof(line), "Placa %d  Cartao: sem", gallery->boardCount());
            d.drawText(line, 3, 17, 255, 255, 255);
        }
        if (WiFi.status() == WL_CONNECTED) snprintf(line, sizeof(line), "%s/fotos", WiFi.localIP().toString().c_str());
        else snprintf(line, sizeof(line), "(sem Wi-Fi)");
        d.drawText(line, 3, 29, r, g, b);
        if (gallery->autoSeconds()) snprintf(line, sizeof(line), "Auto: a cada %d s", gallery->autoSeconds());
        else snprintf(line, sizeof(line), "Auto: so no toque");
        d.drawText(line, 3, 44, 255, 255, 255);
        if (gallery->frameMinutes()) snprintf(line, sizeof(line), "Quadro: a cada %d min", gallery->frameMinutes());
        else snprintf(line, sizeof(line), "Quadro: desligado");
        d.drawText(line, 3, 56, 255, 255, 255);
        d.drawText("Quadro: foto com moldura", 3, 70, 150, 150, 150);
        d.drawText("na tela inicial.", 3, 79, 150, 150, 150);
        const char* labels[4] = {"VER", "AUTO", "QUADRO", "VOLTAR"};
        renderRow(d, labels, r, g, b);
    }

    void renderFocus(IDisplay& d, uint8_t r, uint8_t g, uint8_t b) const {
        if (!focus) return;
        unsigned long now = millis();
        char line[27];
        d.drawText("POMODORO", 6, 3, r, g, b);
        topButton(d, "AJUSTAR", r, g, b);
        snprintf(line, sizeof(line), "%s %d de %d", focus->longBreak() ? "PAUSA LONGA" : focus->onBreak() ? "PAUSA" : "FOCO",
                 focus->round(), CydFocus::ROUNDS);
        centered(d, line, 24, 255, 255, 255);
        focus->clock(now, line, sizeof(line));
        centered(d, line, 42, r, g, b);
        centered(d, focus->running() ? "contando" : focus->started() ? "pausado" : "pronto", 58, 150, 150, 150);
        const char* labels[4] = {focus->running() ? "PAUSA" : "IR", "PULAR", "ZERAR", "VOLTAR"};
        renderRow(d, labels, r, g, b);
    }

    void renderWeather(IDisplay& d, const CydNetInfo& net, uint8_t r, uint8_t g, uint8_t b) const {
        static const char* const WEEK[] = {"Dom", "Seg", "Ter", "Qua", "Qui", "Sex", "Sab"};
        char line[32];
        snprintf(line, sizeof(line), "CLIMA %s", net.city);
        d.drawText(line, 6, 3, r, g, b);
        if (standalone) topButton(d, standalone->showWeather() ? "TELA SIM" : "TELA NAO", r, g, b);
        if (!net.hasWeather) {
            d.drawText("Buscando...", 6, 24, 255, 255, 255);
        } else {
            snprintf(line, sizeof(line), "Agora %dC  %s", (int)net.tempC, CydStandalone::conditionName(net.weatherCode));
            d.drawText(line, 3, 17, 255, 255, 255);
            d.drawText("     max/min chuva", 3, 30, 150, 150, 150);
            struct tm t;
            bool dated = getLocalTime(&t, 0);
            for (int i = 0; i < net.days; i++) {
                const char* day = i == 0 ? "Hoje" : dated ? WEEK[(t.tm_wday + i) % 7] : "+";
                snprintf(line, sizeof(line), "%-4s %2d/%2d %3d%% %s", day, net.maxC[i], net.minC[i], net.rainPct[i],
                         CydStandalone::conditionName(net.dayCode[i]));
                d.drawText(line, 3, 42 + i * 11, i == 0 ? r : 255, i == 0 ? g : 255, i == 0 ? b : 255);
            }
        }
        const char* labels[4] = {"", "", "", "VOLTAR"};
        renderRow(d, labels, r, g, b);
    }

    void renderReminders(IDisplay& d, uint8_t r, uint8_t g, uint8_t b) const {
        if (!standalone) return;
        char line[27];
        d.drawText("AVISOS", 6, 3, r, g, b);
        auto put = [&](const char* name, int minutes, int y) {
            if (minutes) snprintf(line, sizeof(line), "%s: a cada %d min", name, minutes);
            else snprintf(line, sizeof(line), "%s: desligado", name);
            d.drawText(line, 3, y, 255, 255, 255);
        };
        put("Agua", standalone->waterMin(), 22);
        put("Pausa", standalone->pauseMin(), 36);
        d.drawText(standalone->thoughts() ? "Frases: ligadas" : "Frases: desligadas", 3, 50, 255, 255, 255);
        topButton(d, "NOITE", r, g, b);
        d.drawText(standalone->nightQuiet() ? "Mudo das 23h as 7h: sim" : "Mudo das 23h as 7h: nao", 3, 64, 255, 255, 255);
        d.drawText("Toque para mudar.", 3, 77, 150, 150, 150);
        const char* labels[4] = {"AGUA", "PAUSA", "FRASES", "VOLTAR"};
        renderRow(d, labels, r, g, b);
    }

    // --- pagina IA: registro das ultimas atividades das IAs ---------------------------
    // Lista (mais nova em cima), 2 linhas por item: "HH:MM Projeto (Cursor)" na cor e o
    // texto embaixo. Tocar num item mostra o texto inteiro; o botao do canto liga/desliga
    // a IA na tela inicial. As linhas cabem em aiCols letras (26 na fonte 6x8; o menu da Gatinho usa 32).
    static const int AI_LIST_Y = 17, AI_PITCH = 21, AI_ROWS = 4;
    static const int AI_BTN_Y = 102, AI_BTN_H = 24, AI_TEXT_LINES = 7;
    int _aiTop = 0;           // primeiro item da lista na tela
    uint32_t _aiDetail = 0;   // item aberto (id do registro), 0 = lista

    // Copia ate maxCp letras (UTF-8); se nao couber, termina em "...". Devolve as letras.
    static int cutText(const char* s, int maxCp, char* out, size_t cap) {
        int total = 0;
        for (const char* q = s; *q; q++) if (((uint8_t)*q & 0xC0) != 0x80) total++;
        int keep = total <= maxCp ? total : maxCp - 3;
        const char* q = s;
        for (int n = 0; *q && n < keep; n++) {
            q++;
            while (((uint8_t)*q & 0xC0) == 0x80) q++;
        }
        size_t len = (size_t)(q - s);
        if (len + 4 > cap) len = cap - 4;
        memmove(out, s, len);  // out pode ser o proprio s
        out[len] = '\0';
        if (keep < total) strcat(out, "...");
        return keep < total ? maxCp : total;
    }

    static void aiHeader(const CydDev::LogEntry& e, int cols, char* out, size_t cap) {
        char head[64];
        snprintf(head, sizeof(head), "%s %s", e.time, e.project[0] ? e.project : e.source);
        int used = cutText(head, cols, out, cap);
        if (e.project[0] && used + 3 + (int)strlen(e.source) <= cols && strlen(out) + strlen(e.source) + 4 < cap) {
            strcat(out, " (");
            strcat(out, e.source);
            strcat(out, ")");
        }
    }

    static void aiInk(const char* kind, uint8_t& r, uint8_t& g, uint8_t& b) {
        if (!strcmp(kind, "error")) { r = 255; g = 110; b = 110; }
        else if (!strcmp(kind, "ask")) { r = 255; g = 200; b = 80; }
        else if (!strcmp(kind, "done") || !strcmp(kind, "say")) { r = g = b = 255; }
        else { r = g = b = 190; }  // trabalhando (pensando, lendo, editando)
    }

    void renderAi(IDisplay& d, uint8_t r, uint8_t g, uint8_t b) const {
        d.drawText("IA", 6, 3, r, g, b);
        topButton(d, dev && dev->enabled() ? "IA SIM" : "IA NAO", r, g, b);
        int count = dev ? dev->logCount() : 0;
        int open = (dev && _aiDetail) ? dev->logFind(_aiDetail) : -1;
        char line[96];
        if (open >= 0) {  // um item inteiro, com quebra de linha por palavra
            const CydDev::LogEntry& e = dev->logEntry(open);
            aiHeader(e, aiCols, line, sizeof(line));
            d.drawText(line, 3, AI_LIST_Y, r, g, b);
            uint8_t ir, ig, ib;
            aiInk(e.kind, ir, ig, ib);
            const char* p = e.text;
            for (int n = 0; n < AI_TEXT_LINES && *p; n++) {
                while (*p == ' ') p++;
                if (!*p) break;
                const char* q = p;
                const char* lastSpace = nullptr;
                for (int cp = 0; *q && cp < aiCols; cp++) {
                    if (*q == ' ') lastSpace = q;
                    q++;
                    while (((uint8_t)*q & 0xC0) == 0x80) q++;
                }
                if (*q && *q != ' ' && lastSpace) q = lastSpace;  // nao corta palavra
                size_t len = (size_t)(q - p);
                if (len >= sizeof(line)) len = sizeof(line) - 1;
                memcpy(line, p, len);
                line[len] = '\0';
                if (n == AI_TEXT_LINES - 1 && *q) {  // ainda tem texto: termina em "..."
                    char more[100];
                    snprintf(more, sizeof(more), "%s...", line);
                    cutText(more, aiCols, line, sizeof(line));
                }
                d.drawText(line, 3, AI_LIST_Y + 12 + n * 10, ir, ig, ib);
                p = q;
            }
        } else if (!count) {
            centered(d, "Nenhuma atividade ainda.", 44, 150, 150, 150);
            centered(d, "Use o Claude ou o Cursor", 58, 120, 120, 120);
            centered(d, "com o peemo-mini.", 68, 120, 120, 120);
        } else {
            for (int k = 0; k < AI_ROWS && _aiTop + k < count; k++) {
                const CydDev::LogEntry& e = dev->logEntry(_aiTop + k);
                int y = AI_LIST_Y + k * AI_PITCH;
                aiHeader(e, aiCols, line, sizeof(line));
                d.drawText(line, 3, y, r, g, b);
                uint8_t ir, ig, ib;
                aiInk(e.kind, ir, ig, ib);
                cutText(e.text, aiCols, line, sizeof(line));
                d.drawText(line, 3, y + 10, ir, ig, ib);
            }
        }
        bool list = open < 0;
        bool up = list && _aiTop > 0, down = list && _aiTop + AI_ROWS < count, clean = list && count > 0;
        const char* labels[4] = {list ? "SOBE" : "", list ? "DESCE" : "", list ? "LIMPAR" : "", "VOLTAR"};
        const bool on[4] = {up, down, clean, true};
        for (int i = 0; i < 4; i++) {
            if (!labels[i][0]) continue;
            uint8_t cr = i == 3 ? 120 : on[i] ? r : 70, cg = i == 3 ? 120 : on[i] ? g : 70, cb = i == 3 ? 120 : on[i] ? b : 70;
            d.drawRoundedRect(netButtonX(i), AI_BTN_Y, NET_BTN_W, AI_BTN_H, 4, cr, cg, cb);
            uint8_t ink = on[i] ? 255 : 130;
            d.drawText(labels[i], netButtonX(i) + (NET_BTN_W - (int)strlen(labels[i]) * 6 + 1) / 2, AI_BTN_Y + 9, ink, ink, ink);
        }
    }

    void touchAi(int lx, int ly) {
        if (_aiDetail && (!dev || dev->logFind(_aiDetail) < 0)) _aiDetail = 0;  // item saiu do registro
        if (ly < 16 && lx >= TOP_BTN_X - 6) { if (dev) dev->toggle(); return; }
        if (ly >= AI_BTN_Y - 3) {
            for (int i = 0; i < 4; i++) {
                if (lx < netButtonX(i) || lx >= netButtonX(i) + NET_BTN_W) continue;
                if (i == 3) { if (_aiDetail) _aiDetail = 0; else _menuPage = PAGE_MAIN; return; }
                if (_aiDetail || !dev) return;
                int count = dev->logCount();
                if (i == 0 && _aiTop > 0) _aiTop -= AI_ROWS;
                else if (i == 1 && _aiTop + AI_ROWS < count) _aiTop += AI_ROWS;
                else if (i == 2 && count) { dev->clearLog(); _aiTop = 0; }
                if (_aiTop < 0) _aiTop = 0;
                return;
            }
            return;
        }
        if (_aiDetail) { _aiDetail = 0; return; }  // toque no texto aberto volta para a lista
        if (!dev || ly < AI_LIST_Y - 2) return;
        int row = (ly - (AI_LIST_Y - 2)) / AI_PITCH;
        if (row < AI_ROWS && _aiTop + row < dev->logCount()) _aiDetail = dev->logEntry(_aiTop + row).id;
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
            case PAGE_MAIN: return 14;   // Tema, Cor, Brilho, CRT, Jogos, Rede, Musica, IA, Foco, Clima, Avisos, Fotos, Chat, Fechar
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
                static const char* L[] = {"TEMA", "COR", "BRILHO", "", "JOGOS", "REDE", "MUSICA", "", "FOCO", "CLIMA", "AVISOS", "FOTOS", "CHAT"};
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
                    if (i == 12) { _menuPage = PAGE_CHAT; return; }
                    if (i == 11) { _menuPage = PAGE_PHOTOS; if (gallery) gallery->refresh(); return; }
                    if (i >= 8) { _menuPage = i == 8 ? PAGE_FOCUS : i == 9 ? PAGE_WEATHER : PAGE_REMIND; return; }
                    if (i == 7) { _menuPage = PAGE_AI; _aiTop = 0; _aiDetail = 0; return; }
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
            if (dev) dev->dismissAlert();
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
