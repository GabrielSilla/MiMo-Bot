#pragma once

#include <string.h>

// Persistent, personality-independent device toggles set via SOUND/
// SCANLINES (see PROTOCOL.md) — kept separate from Personality because
// they're about how the physical device itself behaves (audio, screen
// post-FX), not Brobot's expression/behavior state that Personality/
// FaceState already model (Personality's own doc comment is explicit that
// it "knows nothing about how any of this gets drawn"). Both default to
// enabled so a PC app that never sends either command sees the same
// behavior Peemo already had before these toggles existed.
class DeviceSettings {
public:
    void onSoundCommand(const char* args) { _soundEnabled = parseOnOff(args, _soundEnabled); }
    void onScanlinesCommand(const char* args) { _scanlinesEnabled = parseOnOff(args, _scanlinesEnabled); }

    bool soundEnabled() const { return _soundEnabled; }
    bool scanlinesEnabled() const { return _scanlinesEnabled; }

    // BRIGHTNESS 0..100 (%). So a CYD aplica (PWM no backlight); nos outros
    // builds o valor e guardado e ignorado. Texto invalido nao muda nada.
    void onBrightnessCommand(const char* args) {
        if (*args < '0' || *args > '9') return;
        int v = 0;
        for (const char* p = args; *p >= '0' && *p <= '9' && v <= 1000; ++p) v = v * 10 + (*p - '0');
        _brightness = v > 100 ? 100 : v;
    }
    int brightness() const { return _brightness; }

private:
    bool _soundEnabled = true;
    int _brightness = 100;
#if BROBOT_CYD
    // CYD: o filtro CRT (franja colorida + tom quente) fica ruim ampliado na
    // tela 320x240, entao nasce desligado. `SCANLINES ON` ainda liga.
    bool _scanlinesEnabled = false;
#else
    bool _scanlinesEnabled = true;
#endif

    // Unrecognized text leaves the setting unchanged rather than picking a
    // default — same "ignore what we don't understand" leniency
    // Protocol::dispatch already applies to unknown commands.
    static bool parseOnOff(const char* args, bool current) {
        if (strcmp(args, "ON") == 0) return true;
        if (strcmp(args, "OFF") == 0) return false;
        return current;
    }
};
