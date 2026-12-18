#pragma once

// Driver de toque da CYD (XPT2046 no SPI COMPARTILHADO com o display), para a
// LovyanGFX. Existe porque o driver embutido (lgfx::Touch_XPT2046):
//   - reinicializa o SPI no init(), e o barramento ja pertence ao display;
//   - usa uma formula de pressao que, medida nesta placa, da "tocado" sempre ou nunca.
// Aqui o init() so prepara o pino CS, e o toque e decidido pela pressao
// medida na placa real: p = z1 + 4095 - z2  (parado ~5, com dedo ~2000-2800).
//
// O pino de interrupcao (36) desta placa nunca cai, entao nao e usado.

#define LGFX_USE_V1
#include <LovyanGFX.hpp>

struct CydTouch : public lgfx::ITouch {
    CydTouch() { _cfg.freq = 1000000; }

    // Pressao minima (0..8190) para contar como toque.
    static constexpr int PRESSURE_MIN = 600;

    bool init(void) override {
        if (_cfg.pin_cs > -1) {
            lgfx::gpio_hi(_cfg.pin_cs);
            lgfx::pinMode(_cfg.pin_cs, lgfx::pin_mode_t::output);
        }
        _inited = true;  // o SPI ja foi inicializado pelo display
        return true;
    }

    void wakeup(void) override {}
    void sleep(void) override {}

    uint_fast8_t getTouchRaw(lgfx::touch_point_t* tp, uint_fast8_t count) override {
        if (!_inited || count == 0) return 0;
        tp->size = 0;

        // 4 quadros de 3 bytes: [comando, resposta alta, resposta baixa].
        uint8_t d[12] = {0xB1, 0, 0,   // Z1
                         0xC1, 0, 0,   // Z2
                         0x91, 0, 0,   // eixo A
                         0xD0, 0, 0};  // eixo B (e desliga o conversor)
        lgfx::spi::beginTransaction(_cfg.spi_host, _cfg.freq, 0);
        if (_cfg.pin_cs > -1) lgfx::gpio_lo(_cfg.pin_cs);
        lgfx::spi::readBytes(_cfg.spi_host, d, 12);
        if (_cfg.pin_cs > -1) lgfx::gpio_hi(_cfg.pin_cs);
        lgfx::spi::endTransaction(_cfg.spi_host);

        auto val = [&](int k) { return (int)(((d[3 * k + 1] << 8) | d[3 * k + 2]) >> 3); };
        int z1 = val(0), z2 = val(1);
        int pressure = z1 + 4095 - z2;
        if (pressure < PRESSURE_MIN) return 0;

        tp->x = val(2);
        tp->y = val(3);
        tp->size = pressure >> 4;
        return 1;
    }
};
