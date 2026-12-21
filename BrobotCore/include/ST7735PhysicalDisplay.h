#pragma once

#include "Config.h"
#include "IDisplay.h"
#include <SPI.h>   // Adafruit_BusIO (pulled in by Adafruit_GFX) needs SPI.h/Wire.h first on newer ESP32 cores
#include <Wire.h>
#include <Adafruit_GFX.h>
#if BROBOT_CYD
// ESP32 CYD: o painel físico é um ILI9341 320x240 (CydPanel.h); o canvas
// lógico 160x128 e todo o código de texto/fonte continuam idênticos, e só o
// present() muda (escala o canvas para a tela maior).
#include "CydPanel.h"
#else
#include <Adafruit_ST7735.h>
#endif

// Drives a physical ST7735S over SPI via Adafruit's GFX/ST7735 libraries.
// Used when VSCREEN == 0.
//
// Draws accumulate into an in-RAM GFXcanvas16 framebuffer rather than
// hitting the panel directly — present() is the only point that touches
// SPI, pushing the whole finished frame at once instead of letting
// main.cpp's per-frame full-screen clear() flash visibly on the glass
// before the redraw lands on top of it.
//
// Confirmed working on an ESP32-C3 SuperMini + a 128x160 ST7735 clone:
// INITR_BLACKTAB, rotation 1. Don't change either without retesting on
// hardware — GREENTAB and rotation 3 were both tried and came out wrong
// (color and orientation respectively) on this exact panel.
class ST7735PhysicalDisplay : public IDisplay {
public:
    ST7735PhysicalDisplay(uint8_t csPin, uint8_t dcPin, uint8_t rstPin);

    void begin();

    int width() const override { return LOGICAL_WIDTH; }
    int height() const override { return LOGICAL_HEIGHT; }

    void clear(uint8_t r, uint8_t g, uint8_t b) override;
    void drawPixel(int x, int y, uint8_t r, uint8_t g, uint8_t b) override;
    void drawRect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b) override;
    void fillRect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b) override;
    void drawRoundedRect(int x, int y, int w, int h, int radius, uint8_t r, uint8_t g, uint8_t b) override;
    void drawText(const char* text, int x, int y, uint8_t r, uint8_t g, uint8_t b, TextFont font = TextFont::LATIN) override;
    void present() override;

    // Toggles the whole CRT post-FX pass in present() (chromatic fringing +
    // warm tint + rolling scanline + vignette — see PROTOCOL.md's SCANLINES
    // command). Not part of IDisplay: this is a hardware-only rendering
    // choice with no analogue on the WPF simulator, so it doesn't belong in
    // the interface both displays mirror (see CLAUDE.md).
    void setScanlinesEnabled(bool enabled) { _scanlinesEnabled = enabled; }

#if BROBOT_CYD
    // Toque da CYD (ver CydPanel.h). Nao faz parte de IDisplay: so existe neste hardware.
    bool cydTouched() { return _tft.touched(); }
    void cydPhotoRow(int y, const uint16_t* px) { _tft.pushRow(0, y, CydPanel::WIDTH, px); }
    void cydMessage(const char* text) { _tft.message(text); }
    void cydClearPanel() { _tft.fillScreen(0); }
    int cydTouchX() { return _tft.touchX(); }
    int cydTouchY() { return _tft.touchY(); }
    void cydSetBrightness(int percent) { _tft.setBrightness(percent); }
    // Tema GATINHO (CydCat.h) desenha direto em 320x240, em faixas, usando a memoria
    // do canvas (160x128x2 = 40960 bytes = 320x64 pixels) enquanto o canvas nao e usado.
    uint16_t* cydBandBuffer() { return _canvas->getBuffer(); }
    static constexpr int CYD_BAND_ROWS = LOGICAL_WIDTH * LOGICAL_HEIGHT / 320;
    void cydPushRect(int x, int y, int w, int h, const uint16_t* px) { _tft.pushRect(x, y, w, h, px); }
    void cydClearSides() { _tft.clearSides(); }
#endif

    // Writes one row of pre-converted RGB565 pixel data (host byte order,
    // same format color565() produces) directly into the canvas's backing
    // buffer, bypassing GFXcanvas16::drawPixel entirely — used only by
    // StreamMode for video streaming (see specs/sender-gba.md), where a
    // real frame is LOGICAL_WIDTH pixels/row and one GFXcanvas16 call per
    // pixel (with its own bounds-check/rotation-switch overhead) would cost
    // far more than a single memcpy needs to. Not part of IDisplay: same
    // reasoning as setScanlinesEnabled — a hardware-only fast path with no
    // Brobot Virtual Display equivalent (the simulator is out of scope for
    // STREAM, see specs/sender-gba.md). No-ops if row is out of range.
    void writeStreamRow(int row, const uint16_t pixelsRGB565[LOGICAL_WIDTH]);

private:
#if BROBOT_CYD
    CydPanel _tft;
#else
    Adafruit_ST7735 _tft;
#endif
    // Criado no begin(): como membro, os 40 KB seriam alocados pelo construtor
    // global, antes do FreeRTOS, e a placa nao iniciava (assert no timer task).
    GFXcanvas16* _canvas = nullptr;
    bool _scanlinesEnabled = true;
};
