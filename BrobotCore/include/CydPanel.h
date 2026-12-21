#pragma once

// Painel físico da ESP32 CYD ("Cheap Yellow Display", ESP32-2432S028R):
// ST7789 240x320 (controlador desta CYD, 2 USB) em SPI2 (HSPI), via LovyanGFX, em paisagem 320x240. Só é usado quando
// BROBOT_CYD == 1 (ver Config.h e ST7735PhysicalDisplay.h).
//
// Por que LovyanGFX e não TFT_eSPI: TFT_eSPI dá tela branca com os cores
// ESP32 3.x/4.x (testado neste hardware). Valores abaixo (ST7789, rotação 1, invert desligado
// , backlight 21+27) foram validados na placa real.
//
// Expõe só o que ST7735PhysicalDisplay precisa: color565 e empurrar uma linha.

#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include "CydTouch.h"

class CydPanel {
public:
    // Os pinos do ST7735 não se aplicam: os da CYD são fixos na placa.
    CydPanel(uint8_t /*cs*/, uint8_t /*dc*/, uint8_t /*rst*/) {}

    static constexpr int WIDTH = 320;
    static constexpr int HEIGHT = 240;

    static uint16_t color565(uint8_t r, uint8_t g, uint8_t b) {
        return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    }

    void begin() {
        // Backlight: GPIO21 na maioria das versões, GPIO27 na versão com 2 USB.
        ledcAttach(21, 5000, 8); ledcWrite(21, 255);
        ledcAttach(27, 5000, 8); ledcWrite(27, 255);
        _gfx.init();
        _gfx.setRotation(1);  // paisagem (3 = girada 180 graus, para o USB do outro lado)
        _gfx.fillScreen(0);
    }

    // Posicao vertical do ultimo toque, em pixels (0..239). Calibrado: topo
    // ~475, base ~3694 (pontos a 12 e 228 px).
    int touchY() const {
        long y = 12 + ((long)_rawVert - 475) * 216 / (3694 - 475);
        return y < 0 ? 0 : (y > 239 ? 239 : (int)y);
    }

    // 0..100 %. Curva quadratica: o olho percebe brilho de forma logaritmica,
    // entao 50% linear parece quase tao claro quanto 100%. Minimo 3% para
    // nunca apagar a tela por engano.
    void setBrightness(int percent) {
        if (percent < 3) percent = 3;
        if (percent > 100) percent = 100;
        int duty = (percent * percent * 255) / 10000;
        ledcWrite(21, duty);
        ledcWrite(27, duty);
    }

    void fillScreen(uint16_t color) { _gfx.fillScreen(color); }

    // true enquanto ha um dedo na tela. Limita a leitura a ~1 a cada 25 ms.
    bool touched() {
        unsigned long now = millis();
        if (now - _lastTouchPollAt >= 25) {
            _lastTouchPollAt = now;
            lgfx::touch_point_t tp;
            _touchedCached = _gfx.getTouchRaw(&tp, 1) > 0;
            if (_touchedCached) {
                _rawHoriz = tp.y;  // nesta CYD o eixo bruto Y e o horizontal...
                _rawVert = tp.x;   // ...e o X e o vertical
            }
        }
        return _touchedCached;
    }

    // Posicao horizontal do ultimo toque, em pixels (0..319). Calibrado na
    // placa: borda esquerda ~446, direita ~3807 (pontos a 12 e 308 px).
    int touchX() const {
        long x = 12 + ((long)_rawHoriz - 446) * 296 / (3807 - 446);
        return x < 0 ? 0 : (x > 319 ? 319 : (int)x);
    }
    // JPEG em tela cheia, ajustado mantendo a proporcao.
    // Tela preta com um aviso no canto (galeria).
    void message(const char* text) {
        _gfx.fillScreen(0);
        _gfx.drawString(text, 8, 8);
    }

    void startWrite() { _gfx.startWrite(); }
    void endWrite() { _gfx.endWrite(); }

    // Empurra uma linha RGB565 (ordem do host, a mesma de color565) em (x, y).
    void pushRow(int x, int y, int w, const uint16_t* pixels) {
        // rgb565_t = ordem do host. Passando uint16_t* puro, a LovyanGFX assume os bytes
        // invertidos e as cores saem trocadas (o cinza do P2M2 virava verde).
        _gfx.pushImage(x, y, w, 1, reinterpret_cast<const lgfx::rgb565_t*>(pixels));
    }

    // Mesmo formato de pushRow, um bloco w x h (tema GATINHO em 320x240, ver CydCat.h).
    void pushRect(int x, int y, int w, int h, const uint16_t* pixels) {
        _gfx.pushImage(x, y, w, h, reinterpret_cast<const lgfx::rgb565_t*>(pixels));
    }

    // Faixas laterais que o canvas ampliado (300 px de largura) nao cobre: depois de
    // uma tela em 320x240 elas ficariam com sobras dela.
    void clearSides() {
        _gfx.fillRect(0, 0, (WIDTH - 300) / 2, HEIGHT, 0);
        _gfx.fillRect(WIDTH - (WIDTH - 300) / 2, 0, (WIDTH - 300) / 2, HEIGHT, 0);
    }

private:
    unsigned long _lastTouchPollAt = 0;
    bool _touchedCached = false;
    int _rawHoriz = 2000;
    int _rawVert = 2000;

    class Lgfx : public lgfx::LGFX_Device {
        lgfx::Panel_ST7789 _panel;
        lgfx::Bus_SPI _bus;
        CydTouch _touch;
    public:
        Lgfx() {
            {
                auto c = _bus.config();
                c.spi_host = SPI2_HOST;
                c.spi_mode = 0;
                c.freq_write = 40000000;
                c.freq_read = 16000000;
                c.pin_sclk = 14; c.pin_mosi = 13; c.pin_miso = 12; c.pin_dc = 2;
                _bus.config(c);
                _panel.setBus(&_bus);
            }
            {
                auto c = _panel.config();
                c.pin_cs = 15; c.pin_rst = -1; c.pin_busy = -1;
                c.panel_width = 240; c.panel_height = 320;
                c.invert = false;
                c.rgb_order = false;
                _panel.config(c);
            }
            {
                // Nesta CYD (2 USB) o XPT2046 divide o SPI do display. O pino de
                // interrupcao (36) nunca cai, entao o toque e detectado so pela pressao.
                auto c = _touch.config();
                c.pin_int = -1; c.bus_shared = true; c.offset_rotation = 0;
                c.spi_host = SPI2_HOST; c.freq = 1000000;
                c.pin_sclk = 14; c.pin_mosi = 13; c.pin_miso = 12; c.pin_cs = 33;
                _touch.config(c);
                _panel.setTouch(&_touch);
            }
            setPanel(&_panel);
        }
    } _gfx;
};
